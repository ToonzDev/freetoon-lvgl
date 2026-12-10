# FreeToon op ReToon

*Hoort bij de [handleiding](HANDLEIDING.md). Geldt voor de Toon 1 en de Toon 2, met FreeToon 1.0.33 of nieuwer.*

> **Nog niet voor iedereen.** FreeToon op ReToon wordt nog getest. Tot het vrijgegeven is, zie je de knop **Naar ReToon** niet. Zie [Vragen](#vragen).

## Inhoud

1. [Wat is ReToon?](#1-wat-is-retoon)
2. [Wat verandert er voor jou?](#2-wat-verandert-er-voor-jou)
3. [Wat heb je nodig](#3-wat-heb-je-nodig)
4. [Overstappen: Naar ReToon](#4-overstappen-naar-retoon)
5. [Terug: naar ReToon zelf of naar de originele software](#5-terug-naar-retoon-zelf-of-naar-de-originele-software)
6. [FreeToon bijwerken op ReToon](#6-freetoon-bijwerken-op-retoon)
7. [Bekende beperkingen](#7-bekende-beperkingen)
8. [Vragen](#vragen)

---

## 1. Wat is ReToon?

**ReToon** is een nieuw, open besturingssysteem voor de Toon 1 en de Toon 2. Het is gemaakt door **Igor (TheHogNL)** van de Toon Software Collective: <https://github.com/ToonSoftwareCollective/ReToon>. Dank aan Igor, die FreeToon op ReToon mogelijk maakte en al onze vragen beantwoordde.

Normaal draait FreeToon op de **originele software** van de Toon (van Eneco/Quby). FreeToon is dan alleen het scherm. De thermostaat, de meteradapter, Z-Wave en de statistieken doen de programma's van Eneco.

Op ReToon draait **geen enkel programma van Eneco** meer:

| Onderdeel | Op de originele software | Op ReToon |
|---|---|---|
| Het scherm | FreeToon | FreeToon (hetzelfde) |
| Thermostaat en ketel | Eneco | **ReToon** (`toon-boilerd`) |
| WiFi | Eneco | ReToon |
| Meteradapter, slimme stekkers (Z-Wave) | Eneco | **FreeToon**, met een eigen Z-Wave-programma |
| Statistieken (geschiedenis) | Eneco | **FreeToon**, in een eigen opslag |
| Berichten in de inbox | Eneco | FreeToon |

ReToon staat **naast** de originele software. Er wordt niets van de originele software verwijderd. Je kunt dus altijd terug.

---

## 2. Wat verandert er voor jou?

### Wat hetzelfde blijft

- Het beginscherm, de indeling, het dimscherm, de thema's.
- De thermostaat: de gewenste temperatuur, **Comfort / Thuis / Slapen / Weg**, het weekprogramma en de voorkeurstemperaturen. Een wijziging gaat binnen een paar seconden naar ReToon.
- Weer, agenda, afval, nieuws, meldingen, Telegram, animaties.
- Alle koppelingen: Home Assistant, Homey, Domoticz, Philips Hue, HomeWizard, MQTT.
- De **Marketplace** en je apps.
- De statistieken, met al je oude geschiedenis (zie hieronder).
- Je slimme stekkers en de meteradapter. Je hoeft niets opnieuw te koppelen.
- Bediening in de browser (`http://<toon>:10081/`) en het bijwerken van FreeToon.

### Wat anders is

- **De thermostaat is van ReToon.** ReToon regelt de ketel, ook als FreeToon even herstart. Een paar instellingen zijn daarom van ReToon. In FreeToon zie je ze, maar je kunt ze niet wijzigen; er staat **Geregeld door ReToon** bij:
  - de **correctie binnentemperatuur**;
  - **voorverwarmen** (ReToon leert dat zelf);
  - de **verwarmingsinstallatie** (OpenTherm of Aan/Uit).

  Die stel je in via de webinterface van ReToon (zie [hoofdstuk 5](#retoon-zelf-bekijken)).
- **De verwarming aan of uit** is ook van ReToon, maar die zet je wel in FreeToon: **Instellingen → Verwarming → Verwarming (ReToon)**. Staat de verwarming uit, dan krijgt de ketel geen warmtevraag (alleen de vorstbeveiliging werkt). FreeToon laat dat dan duidelijk zien, zie [hoofdstuk 4](#4-overstappen-naar-retoon).
- **De kamertemperatuur** kan een paar tienden afwijken van wat je gewend was. ReToon corrigeert de temperatuur voor de warmte van de Toon zelf en het scherm.
- **Niet beschikbaar op ReToon:**
  - de **Ketel-log** op de pagina `/logs`;
  - **Ketel via Toon** (de ketel aan een andere Toon);
  - **OT Bridge** en de knop **Test** voor de keteladapter bij Adapters;
  - de **bootkiezer** en **Naar standaard qt-gui**;
  - **Verbreken** in het WiFi-scherm (verbinden met een ander netwerk kan wel).
- **De meteradapter** stel je in via **Instellingen → Adapters → Beheren**, zoals je gewend bent. FreeToon herkent welk model meteradapter je hebt en biedt alleen aan wat dat model kan. Een **watermeter** op de meteradapter kan alleen met het nieuwste model. Zolang FreeToon het model nog niet kent, kun je de instellingen alleen bekijken.
- **De statistieken** komen uit FreeToon's eigen opslag. Bij de overstap zet FreeToon je hele geschiedenis daarin over. Daarna houdt FreeToon alles zelf bij: stroom, gas, teruglevering, zon, water, de CV-druk en je stekkers. De **branduren van de ketel** worden op ReToon niet bijgehouden.
- **Z-Wave** doet FreeToon zelf, met een eigen programma. Gebruik je in ReToon de Z-Wave-koppeling met Home Assistant (Z-Wave JS)? Dan neemt FreeToon de Z-Wave-chip over zolang FreeToon draait. Z-Wave JS werkt dan niet. Zie [Vragen](#vragen).
- **Geluid:** op ReToon kan FreeToon een geluid laten horen bij een nieuw bericht, een melding of de deurbel. Dat staat standaard uit. Zie [Geluid](#geluid).

### Geluid

Alleen op ReToon heeft de Toon geluid; de originele software heeft dat niet. Op de Toon 2 is het een kleine zoemer: duidelijk, maar zacht. Een Toon 1 geeft alleen geluid als er een luidspreker in zit.

Je stelt het in bij **Instellingen → Geluid** (die tegel zie je alleen op ReToon):
- **Geluid**: de hoofdschakelaar. Staat standaard **uit**.
- **Nieuwe berichten**: een kort "pling" als er een nieuw bericht in je inbox komt. Berichten die er al stonden toen FreeToon startte, klinken niet.
- **Meldingen van buiten**: een piep bij een melding op het scherm (zie **Instellingen → Meldingen**). Een *info*-melding geeft één piep, *normal* twee, *urgent* een alarmtoon die drie keer klinkt.
- **Deurbel**: een "ding-dong" als de deurbel gaat (de deurbel via Home Assistant). De **Camera**-tegel zelf geeft geen geluid.
- **Volume**: 0 tot 100%.
- **Stille uren**: standaard van 23:00 tot 07:00 geen geluid. Met **Urgent en deurbel ook in stille uren** (standaard aan) klinken een urgente melding en de deurbel toch.
- **Test**: speelt alle geluiden na elkaar, ook als Geluid uit staat.

Hetzelfde bericht of dezelfde melding klinkt maar één keer, en hetzelfde soort geluid hooguit eens per 10 seconden.

---

## 3. Wat heb je nodig

- **FreeToon 1.0.33 of nieuwer** op de originele software. Werk eerst bij via **Instellingen → Update**.
- De app **ReToon** uit de **ToonStore**. FreeToon gebruikt die app om ReToon te installeren en te starten.
- **Internet** op de Toon. De eerste keer haalt de ReToon-app ReToon op.
- **Vrije ruimte op een Toon 1:** ReToon heeft ongeveer **15 MB** vrij nodig in `/mnt/data`. Controleer dit via SSH:

  ```
  df -h /mnt/data
  ```

  Staat er bij *Avail* minder dan 15 MB? Verwijder dan eerst wat je niet meer gebruikt, bijvoorbeeld een app uit de Marketplace. Een Toon 2 heeft ruimte genoeg.
- **Je statistieken overgezet.** Dat doet FreeToon zelf bij de eerste tik op **Naar ReToon** (zie hieronder). Het kan een paar minuten duren.
- **Niet als tweede Toon.** Is deze Toon een kopie van een andere Toon (**Clientmodus**)? Stap dan nog niet over. Op ReToon wordt een tweede Toon nu nog een gewone thermostaat.

---

## 4. Overstappen: Naar ReToon

1. Open **Instellingen → UI-modus**.
2. Tik op **Naar ReToon...**. Je ziet een venster met uitleg. Tik op **Naar ReToon**.
3. **De statistieken.** FreeToon controleert eerst of al je geschiedenis in de eigen opslag staat.
   - Is dat zo, dan gaat hij meteen door.
   - Is dat nog niet zo, dan begint FreeToon met overzetten en zie je bijvoorbeeld *"De statistieken worden eerst overgezet naar FreeToon's eigen opslag"*. Tik op **Sluiten**, wacht een paar minuten en probeer het opnieuw.
   - Bij *"Er is te weinig vrije ruimte"*: maak ruimte vrij (zie [hoofdstuk 3](#3-wat-heb-je-nodig)) en probeer het opnieuw.
4. **ReToon wordt gestart.** Je ziet de voortgang in stappen, bijvoorbeeld *"Stap 2 van 7: ..."*. De eerste keer haalt de app ReToon op; dat duurt enkele minuten. **Haal in die tijd de stroom er niet af.**
5. **De Toon herstart vanzelf.** Je ziet eerst het logo van ReToon. Daarna verschijnt FreeToon, met je eigen beginscherm. Op een Toon 1 staat het logo ongeveer 10 seconden.
6. **Controleer na de overstap:**
   - **Instellingen → UI-modus** toont *Huidige UI: FreeToon op ReToon*.
   - De **kamertemperatuur** en de **gewenste temperatuur** kloppen.
   - **Staat de verwarming aan?** ReToon laat de verwarming na de installatie **uit** tot je die zelf aanzet. Dan krijgt de ketel geen warmtevraag, ook al zie je een gewone gewenste temperatuur. FreeToon toont dan een rode melding **Verwarming staat uit in ReToon** op de thermostaat (beginscherm en thermostaatscherm). Tik op **Verwarming aanzetten** en bevestig. Je kunt de verwarming ook aan- en uitzetten via **Instellingen → Verwarming → Verwarming (ReToon)**. Warm water werkt ook als de verwarming uit staat.
   - Je **statistieken** tonen je oude geschiedenis.
   - Je **stekkers** schakelen en de **meteradapter** geeft standen (Instellingen → Adapters).

**Lukt het niet?** Het venster zegt wat er mis is:

| Melding | Wat te doen |
|---|---|
| *De Z-Wave-driver van FreeToon ontbreekt* of *het opstartscript van FreeToon voor ReToon kon niet worden geplaatst* | Werk FreeToon bij (**Instellingen → Update**) en probeer het opnieuw |
| *De ReToon-app kon niet gestart worden* | Controleer of de app ReToon uit de ToonStore geïnstalleerd is |
| *Geen antwoord van de ReToon-app* | Probeer het later opnieuw, of start ReToon vanuit de ReToon-app op de originele software |
| Een foutmelding van de ReToon-app zelf, bijvoorbeeld over de download | Controleer de internetverbinding en de vrije ruimte, en probeer het opnieuw |

Komt ReToon niet goed op, dan start de Toon (zo nodig na een herstart) weer de originele software, met FreeToon.

---

## 5. Terug: naar ReToon zelf of naar de originele software

Er zijn twee manieren om terug te gaan. Ze zijn niet hetzelfde.

### Terug naar ReToon (het scherm van ReToon zelf)

**Instellingen → UI-modus → Terug naar ReToon...**
- FreeToon sluit af en **het eigen scherm van ReToon** neemt het over.
- ReToon blijft de ketel regelen.
- FreeToon's Z-Wave gaat uit; staat in ReToon Z-Wave aan, dan krijgt ReToon de chip weer.
- **Terug naar FreeToon:** herstart de Toon.

#### ReToon zelf bekijken

Het eigen scherm van ReToon is handig om de **webinterface van ReToon** te openen. Tik op de **(i)** in de balk onderaan: je ziet het adres, het wachtwoord en een QR-code die de webinterface opent (al ingelogd). Daar stel je in wat van ReToon is: de thermostaat (aan of uit), de temperatuurcorrectie, de verwarmingsinstallatie, en **Always start ReToon**.

### Terug naar de originele software

- **Herstart de Toon** (**Instellingen → UI herstarten → Toon herstarten**, of even de stroom eraf). Een herstart start de **originele software**, met FreeToon zoals voor de overstap.
- **Behalve** als **Always start ReToon** aan staat in de webinterface van ReToon (Settings → System → Starting up). Dan start de Toon na een herstart weer ReToon, met FreeToon. Wil je terug naar de originele software, zet die schakelaar dan eerst uit en herstart.
- **Weer naar ReToon:** gewoon opnieuw **Naar ReToon**. De ReToon-app installeert dan meteen de nieuwste ReToon.

**Let op als je heen en weer gaat:**
- Wat je op ReToon verandert aan het **weekprogramma** en de **voorkeurstemperaturen**, gaat niet mee terug naar de originele software. Bij een nieuwe overstap neemt de ReToon-app die van de originele software weer over.
- De **statistieken** over de tijd op ReToon staan in FreeToon's eigen opslag. Bij de overstap heeft FreeToon ingesteld dat het op de originele software ook uit die opslag leest, dus je ziet daar ook de periode op ReToon. FreeToon houdt die opslag op de originele software gewoon bij (en de statistieken van Eneco ook), dus er gaat in geen van beide richtingen iets verloren.

### Terug naar de Eneco-interface

Eerst terug naar de originele software (zie hierboven). Daarna, zoals altijd: **Instellingen → UI-modus → Naar standaard qt-gui...** (zie [hoofdstuk 1 van de handleiding](HANDLEIDING.md#terug-naar-de-originele-eneco-interface)).

### FreeToon op ReToon uitzetten

Wil je ReToon gebruiken **zonder** FreeToon, en FreeToon op de originele software houden? Voer dan via SSH uit:

```
chmod -x /mnt/data/toon-os/bootscripts/99-freetoon.sh
```

Na een herstart start ReToon zijn eigen scherm. FreeToon laat dat zo, ook na een update. Alleen een nieuwe **Naar ReToon** zet FreeToon op ReToon weer aan. Het bestand weggooien (`rm` in plaats van `chmod -x`) werkt ook.

---

## 6. FreeToon bijwerken op ReToon

Dat gaat zoals je gewend bent:
- de **melding** met **Installeer nu**;
- **Instellingen → Update → Controleer**;
- **Auto-update 's nachts** en **Apps ook automatisch**.

FreeToon werkt dan alleen zijn eigen bestanden bij en herstart. ReToon zelf en de originele software blijven ongemoeid.

**ReToon zelf bijwerken.** "Naar ReToon" installeert altijd de nieuwste ReToon (de ReToon-app haalt de laatste versie op). Daarna werkt ReToon zich alleen vanzelf bij als je dat in ReToon aanzet (automatisch bijwerken staat standaard uit). Laat dat voorlopig uit: ReToon laat vóór zo'n update 30 seconden een aftelling zien op zijn eigen scherm, en dat scherm is uit zolang FreeToon draait. De Toon zou dan zonder waarschuwing herstarten (FreeToon komt daarna vanzelf terug). Een nieuwe ReToon-versie installeer je door in de originele software nog eens **Naar ReToon** te kiezen, of via de webpagina van ReToon.

---

## 7. Bekende beperkingen

- **Tweede Toon (clientmodus):** nog niet. Op ReToon wordt een tweede Toon een gewone thermostaat.
- **Ketel via Toon:** niet op ReToon.
- **Ketel-log:** niet op ReToon.
- **Branduren van de ketel:** worden op ReToon niet bijgehouden.
- **Z-Wave JS (Home Assistant) en FreeToon** kunnen de Z-Wave-chip niet tegelijk gebruiken.
- **Een enkele Marketplace-app** die zijn gegevens via de Eneco-software doorgeeft, toont op ReToon niets.
- **ReToon is nog in ontwikkeling.** Lees ook de documentatie van ReToon: <https://github.com/ToonSoftwareCollective/ReToon>.

---

## Vragen

**Waarom zie ik geen "Naar ReToon"?**
- FreeToon op ReToon wordt nog getest en is nog niet voor iedereen vrijgegeven. Tot dan is de knop verborgen. Hij verschijnt in een volgende versie van FreeToon.
- Daarna zie je de knop alleen als de app **ReToon** uit de ToonStore geïnstalleerd is.
- Op ReToon zelf zie je **Terug naar ReToon** in plaats van **Naar ReToon**.

**Moet ik overstappen?**
Nee. FreeToon op de originele software blijft gewoon werken en wordt bijgewerkt. ReToon is voor wie geen programma's van Eneco meer wil, of de Toon met ReToon ook voor Home Assistant wil gebruiken.

**Is mijn geschiedenis veilig?**
Ja. FreeToon zet de geschiedenis over voordat ReToon start, en de statistieken van Eneco blijven op de originele software staan. Er wordt niets verwijderd.

**Ik gebruik Z-Wave JS in Home Assistant via ReToon. Wat nu?**
Zolang FreeToon draait, heeft FreeToon de Z-Wave-chip. Wil je Z-Wave aan ReToon en Home Assistant laten, maak dan via SSH dit bestand aan en herstart de Toon:

```
touch /mnt/data/freetoon_zwave_off
```

FreeToon toont dan geen Z-Wave-apparaten en geen meteradapter.

**Werkt de bediening in de browser nog?**
Ja, op hetzelfde adres: `http://<toon>:10081/`. De webinterface van ReToon zelf zit op `http://<toon>/`.

**Ik zie "Geregeld door ReToon". Waar stel ik dat in?**
In de webinterface van ReToon. Zie [ReToon zelf bekijken](#retoon-zelf-bekijken).

**Mijn Toon start na een herstart de originele software. Is dat fout?**
Nee, dat is hoe ReToon werkt. Zet **Always start ReToon** aan in de webinterface van ReToon als je ReToon wilt houden.

Vragen, fouten en wensen zijn welkom op het forum of op GitHub: <https://github.com/ToonzDev/freetoon-lvgl>.
