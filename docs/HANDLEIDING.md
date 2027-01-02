# FreeToon: handleiding

*Voor FreeToon 1.0.51 en nieuwer. Geldt voor de Toon 1 en de Toon 2.*

FreeToon is een nieuwe, open schil voor de (geroote) Eneco/Quby **Toon** en **Toon 2**. Het vervangt alleen wat je op het scherm ziet. De techniek eronder blijft de originele software van de Toon: de thermostaatregeling, de aansturing van de ketel, de meteradapter, Z-Wave en WiFi. Je kunt daardoor altijd terug naar de originele Eneco-interface.

Deze handleiding legt uit hoe je FreeToon bedient en instelt. De schermafdrukken komen van een Toon 2 (1024 x 600). Op een Toon 1 (800 x 480) ziet alles er hetzelfde uit, alleen kleiner:

![Toon 1](handleiding/60-toon1-home.png)

> De getallen op de schermafdrukken (verbruik, meterstanden, agenda) zijn voorbeeldgegevens.

## Inhoud

1. [Installeren, bijwerken en terug naar Eneco](#1-installeren-bijwerken-en-terug-naar-eneco)
2. [Het hoofdscherm](#2-het-hoofdscherm)
3. [De indeling aanpassen](#3-de-indeling-aanpassen)
4. [Het dimscherm](#4-het-dimscherm)
5. [Thermostaat, programma en ketel](#5-thermostaat-programma-en-ketel)
6. [Weer](#6-weer)
7. [Statistieken](#7-statistieken)
8. [Apparaten: lampen, stekkers en zonwering](#8-apparaten-lampen-stekkers-en-zonwering)
9. [Energie, water en zon koppelen](#9-energie-water-en-zon-koppelen)
10. [Integratie-tegels en de Marktplaats](#10-integratie-tegels-en-de-marktplaats)
11. [Meldingen en Telegram](#11-meldingen-en-telegram)
12. [Agenda, afval, nieuws, familie en animaties](#12-agenda-afval-nieuws-familie-en-animaties)
13. [Op afstand: browser, telefoon, tweede Toon en VNC](#13-op-afstand-browser-telefoon-tweede-toon-en-vnc)
14. [Alle instellingen van A tot Z](#14-alle-instellingen-van-a-tot-z)
15. [Problemen oplossen](#15-problemen-oplossen)

---

## 1. Installeren, bijwerken en terug naar Eneco

### Wat heb je nodig

- Een **geroote** Toon 1 of Toon 2 (met SSH-toegang). Een Toon met de ToonStore van de Toon Software Collective is geroot.
- Een internetverbinding op de Toon, voor het downloaden en voor het weer.

### Installeren

**Via de ToonStore (makkelijkst).** Installeer de app **FreeToon** uit de ToonStore en start de installatie vanuit die app. De Toon haalt de nieuwste versie op en start daarna in FreeToon.

**Via SSH.** Log in op de Toon (`root`) en voer uit:

```
curl -fsSL https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/main/scripts/toon-selfinstall.sh | sh
```

Het script doet het volgende:
- het haalt de nieuwste release op en controleert de downloads;
- het zet FreeToon en de hulpprogramma's in `/mnt/data/`;
- het richt het opstarten in en start de interface.

### Bijwerken

- **Melding:** FreeToon kijkt één keer per dag of er een nieuwe versie is. Is die er, dan opent het updatescherm één keer vanzelf en staat er een groene balk op het hoofdscherm. Sluit je het updatescherm, dan wordt de balk een klein groen icoon naast het tandwiel. Een tik daarop opent het updatescherm weer.
- **Liever geen grote melding?** Kies in **Instellingen → Systeem → Info en updates → Updates** bij **Update melden met** het plaatje **Cijfer bij tandwiel**. Er opent dan niets meer vanzelf en er komt geen balk; je ziet alleen een rood cijfer op het tandwiel. In Instellingen staat een update van FreeToon of ReToon met een cijfer op **Systeem** en op de tegel **Info en updates**. Updates van apps staan met een cijfer op **Apps**, die vind je bij **Apps → Marktplaats**.
- **Zelf kijken:** via **Instellingen → Systeem → Info en updates**. Dit venster controleert bij het openen of er iets nieuws is (hooguit eens per tien minuten); een nieuwe versie staat oranje achter de versie die je draait. De tegel **Updates** opent het updatescherm. Daarin:
  - **Kanaal:** *Stabiel* of *Beta*. Stabiel is de standaard. Met Beta krijg je ook testversies aangeboden. Vanaf versie 1.0.56 staat elke Toon na het bijwerken één keer op Stabiel; wil je testversies, kies dan opnieuw Beta. Daarna blijft je keuze staan.
  - **Automatisch bijwerken** in het blok FreeToon: installeert een nieuwe versie 's nachts rond 02:00 vanzelf.
  - **Automatisch bijwerken** in het blok Apps: werkt ook de apps uit de Marktplaats vanzelf bij.
  - **Release-notes...:** wat er nieuw is, op het hele scherm.
- **Tijdens de update** zie je de voortgang in stappen. Aan het eind herstart de interface: het scherm toont even het FreeToon-logo en daarna het hoofdscherm.

![Update](handleiding/30-inst-update.png)

### Terug naar de originele Eneco-interface

- **Bij het opstarten.** De Toon toont 10 seconden **Keuze scherm-stijl**, met drie knoppen:
  - **Start Tegel-stijl:** FreeToon zoals in deze handleiding.
  - **Start Oude Toon-stijl:** FreeToon met een hoofdscherm dat op de originele Toon lijkt.
  - **Start Originele Toon:** de originele Eneco-interface.

  Tik je niets aan, dan start je vorige keuze. Wat je kiest blijft bewaard voor de volgende keer.
- **Vanuit FreeToon.** Kies in **Instellingen → Systeem → Stijl en systeem** de knop **Kies dit scherm** onder **Originele Toon**. Met **Toon keuzescherm bij het opstarten** zet je in hetzelfde venster het keuzescherm aan of uit.

![Keuze scherm-stijl bij het opstarten](handleiding/50-bootpicker.png)

![Stijl en besturingssysteem](handleiding/30-inst-ui-modus.png)

---

## 2. Het hoofdscherm

![Hoofdscherm](handleiding/01-home.png)

Standaard zie je:
- **links:** de klok en de thermostaat;
- **midden:** de agenda;
- **rechts:** afval, energie, ventilatie, familie en water;
- **onderaan:** de weersverwachting per 3 uur.

De tegels **Energie** en **Water** tonen onderaan een klein staafdiagram van vandaag, per uur (van middernacht tot nu; de staaf van het lopende uur is feller). Een regeltje erboven zegt wat het is en wat het hoogste uur was, bijvoorbeeld "stroom per uur, piek 1,2 kWh". Op de Energie-tegel staat het stroomverbruik van het net omhoog (paars) en de opwek omlaag (oranje): de zonnepanelen als je die gekoppeld hebt, anders de teruglevering. Op de Water-tegel staan de liters per uur (blauw). Na een herstart vult de Toon de eerdere uren van vandaag aan uit de historie; een uur zonder historie blijft leeg. Wil je de staafjes niet op de Energie-tegel, zet dan **Instellingen → Scherm → Verbruik → Uurbalken in de Energie-tegel** uit.

**Wat het huis vandaag verbruikte, en de zon.** Met zonnepanelen is het getal op de Energie-tegel wat er van of naar het net gaat, niet wat je huis gebruikt. Zet **Instellingen → Scherm → Verbruik → Totaal vandaag: huis en zon** aan voor een extra regel, bijvoorbeeld "Vandaag: huis 8,4 kWh, zon 5,1 kWh" (op een smalle tegel korter). *Huis* is alles wat je huis sinds middernacht verbruikte: de stroom van het net plus de opwek, min wat je teruglevert. Een laadpaal telt daarin mee.
- De regel staat er alleen als hij past. Zie je hem niet, maak de tegel dan een rij hoger. Op een lage tegel verdwijnen de staafjes om er plaats voor te maken.
- Dezelfde totalen staan op het grote scherm van **Energiestroom** (tik op die tegel), ook als deze schakelaar uit staat. Bij **Net** zie je daar ook wat je vandaag van het net kreeg en, met zonnepanelen, wat je teruggaf (**Terug**).
- Het totaal van het huis kan de eerste dag ontbreken: de Toon bewaart de meterstanden van middernacht en heeft die pas na de eerste nacht. Dat geldt ook als de Toon rond middernacht uit stond. Zolang staat er alleen "Zon vandaag".
- Heb je bij Energiestroom een thuisbatterij gekozen, dan is er geen totaal van het huis: wat de batterij in ging zou dan als verbruik meetellen.

### Wat gebeurt er als je tikt

| Op het scherm | Tikken | Lang ingedrukt houden |
|---|---|---|
| **Thermostaat** | **+ / −** past de gewenste temperatuur aan; **Comfort / Thuis / Slapen / Weg** kiest een programma; tik op de temperatuur voor het [thermostaatscherm](#5-thermostaat-programma-en-ketel) | — |
| **Energie** | [Statistieken](#7-statistieken) | Tegels toewijzen |
| **Water** | Statistieken (water) | Tegels toewijzen |
| **Afval** | Ophaaldata | — |
| **Agenda** | Agenda met afspraken | — |
| **Ventilatie** | Knoppen Laag / Hoog / Auto / Timer | Tegels toewijzen |
| **Familie** | Kaart met waar iedereen is | Tegels toewijzen |
| **Weersverwachting** | [Weerscherm](#6-weer) met radar | — |
| **Bliksem-knop** (rechtsboven) | [Apparaten](#8-apparaten-lampen-stekkers-en-zonwering). De knop verschijnt zodra er een koppeling met lampen of stekkers is, behalve als je al een tegel Lampen en scenes of een tegel Slimme stekker in je indeling hebt. | — |
| **Envelop met een getal** (rechtsboven) | De inbox: berichten van de Toon, van FreeToon en [meldingen](#11-meldingen-en-telegram). Is er iets ongelezen, dan staat de envelop met het aantal ook rechtsboven op het dimscherm; een tik daarop zet het scherm aan en opent de inbox meteen (uit te zetten in Instellingen > Scherm > Dimscherm). | — |
| **Tandwiel** (rechtsboven) | [Instellingen](#14-alle-instellingen-van-a-tot-z) | Scherm direct dimmen |

**Vegen:**
- **naar links:** naar de volgende pagina (er kunnen er vijf zijn);
- **naar rechts:** een pagina terug; op de eerste pagina opent dit Apparaten.

De stipjes rechtsonder laten zien op welke pagina je bent. Ernaast staat het nummer van de volgende pagina (bijvoorbeeld **2 >**): tik rechtsonder om meteen naar die pagina te gaan, zonder te vegen. Op de laatste pagina brengt die tik je terug naar het hoofdscherm. Handig als je bij het vegen per ongeluk een tegel aantikt.

**Een andere indeling kiezen:** houd je vinger op de stipjes rechtsonder. Er opent een venster met je opgeslagen indelingen; degene die je nu gebruikt heeft een vinkje. Tik een andere aan en alle pagina's wisselen, zonder dat het scherm opnieuw start. Zo heb je bijvoorbeeld een rustige indeling voor de avond en een volle voor overdag. Hoe je een indeling maakt, staat bij [Opgeslagen indelingen](#3-de-indeling-aanpassen).

![Indeling kiezen](handleiding/02b-indeling-kiezen.png)

### Pagina 2 tot en met 5

Je kunt tot **vijf pagina's** maken. Op elke pagina kan elke tegel staan, ook een tegel die al op een andere pagina staat, met op elke pagina zijn eigen plek en grootte. Zo kan de thermostaat groot op pagina 1 staan en klein op pagina 3. Op één pagina staat elke soort tegel één keer; alleen van de Integratie-tegels kunnen er meer op (4 op pagina 1, tot 12 op de andere). Een pagina zonder tegels wordt overgeslagen, behalve pagina 2.

Op pagina 2 staan in het begin vier **Integratie-tegels**. Dat zijn tegels die je zelf koppelt aan een app uit de Marktplaats, een apparaat uit Home Assistant, Domoticz of Homey, of de WiFi-QR-code. Een lege tegel toont **"Tik om te koppelen"**.

Het **tandwiel** staat op elke pagina rechtsboven. Kies je daar **Weergave → Tegelindeling**, dan opent de [indeling](#3-de-indeling-aanpassen) van de pagina waar je was.

![Pagina 2](handleiding/02-home-pagina2.png)

### Licht thema en Oude Toon-stijl

- **Licht thema:** kies **Licht** bij **Instellingen → Scherm → Uiterlijk → Kleurthema**. Alle schermen worden dan licht. De andere kleurthema's zijn Blauw, Donker en Kleurrijk.
- **Oude Toon-stijl:** met **Instellingen → Systeem → Stijl en systeem** geef je het hoofdscherm de look van de originele Toon. Je kiest hem ook in het keuzescherm bij het opstarten.

![Licht thema](handleiding/01b-home-licht.png)

![Oude Toon-stijl](handleiding/01c-home-stockthema.png)

---

## 3. De indeling aanpassen

Via **Instellingen → Weergave → Tegelindeling**. Hier regel je alles van je tegels op één plek: waar ze staan, hoe groot ze zijn en wat ze laten zien, op het hoofdscherm, op pagina 2 tot en met 5 en op het dimscherm. Houd je op het hoofdscherm een tegel lang ingedrukt, of tik je op een lege tegel, dan opent dit scherm met die tegel gekozen (alleen bij tegels waarvan je de inhoud kiest).

![Indeling](handleiding/13-indeling.png)

- **Een tegel selecteren:** tik erop.
- **Knoppen bovenaan**, voor de geselecteerde tegel:
  - **Verplaats:** sleep de tegel naar een andere plek, of tik een van de gestippelde vakken aan.
  - **Formaat:** op de randen van de tegel staan knopjes met − en +. Daarmee maak je hem aan die kant kleiner of groter. Een + staat er alleen als er ruimte is.
  - **Inhoud:** rechts kies je wat de tegel laat zien. Zie [hieronder](#wat-een-tegel-laat-zien).
  - **De prullenbak:** haalt de tegel weg.
- **Knoppen onderaan:**
  - **Pagina 1**, **2** tot en met **5** en **Dimscherm:** welke indeling je bewerkt. Pagina 1 is het hoofdscherm. Zet je een tegel op een lege pagina, dan komt die pagina erbij.
  - **+ Tegel:** opent het venster **Tegel toevoegen**. Links staat een kaartje van de pagina met de **vrije plekken** (met hun maat, bijvoorbeeld 4x2); tik een plek om te zien welke tegels erin passen. Rechts kies je een tegel in vijf tabs: **Tijd en weer**, **Huis**, **Info**, **Energie** en **Apps** (Integratie en de apps van Marktplaats). Elke tegel staat er als een klein plaatje, door de Toon zelf getekend met je eigen gegevens (zoals je afvalkalender of je stroomverbruik); de plaatjes verschijnen een voor een, alleen voor de tab die je ziet. Een tegel die meer maten kent, staat gestapeld en zegt bijvoorbeeld "2x2 tot 6x4": tik hem en kies de grootte, elk als eigen plaatje, met **Toevoegen**; **Andere tegel kiezen** brengt je terug. Een tegel met maar één maat voeg je met een tik toe. De tegel komt op de gekozen plek. Is er geen vrije plek, dan staat er "Geen vrije plek" en schuiven de andere tegels op. **Terug** (of het kruisje) sluit het venster zonder iets toe te voegen. Onder het kaartje staan nog twee knoppen. **Vul lege plekken** zet op elke vrije plek een tegel die bij de andere tegels van de pagina past. **Voorbeeldpagina's...** maakt een hele pagina voor je, zie [Voorbeeldpagina's](#voorbeeldpaginas). **Andere tegel...** (bij **Inhoud**) gebruikt dezelfde lijst om de geselecteerde tegel te vervangen, op zijn eigen maat.
  - **Opgeslagen indelingen:** bewaar verschillende indelingen onder een naam (**Opslaan als nieuwe...**) en wissel ertussen. Een indeling bewaart ook wat de tegels laten zien: de app of het apparaat, de kleur en het wisselen. Kom je terug bij een indeling, dan staat alles er weer zoals je hem achterliet. Het dimscherm hoort er niet bij; dat blijft hetzelfde. Een indeling is het geheel: alle pagina's. Achter elke indeling staan **Gebruik** (alle pagina's nu tonen), **Bewerk** (aanpassen; met **Opslaan** komt hij op het scherm) en **Verwijderen** (niet bij de indeling die je nu gebruikt). Snel wisselen kan ook vanaf het hoofdscherm: houd de stipjes rechtsonder ingedrukt. **Kopieer pagina 1 -> 2** zet dezelfde tegels als op je hoofdscherm op pagina 2, met wat ze laten zien, **Standaard terugzetten** zet de standaardtegels terug in de indeling die je nu bewerkt; de Toon vraagt het eerst.
- **Opslaan** zet de nieuwe indeling op het scherm; het hoofdscherm start dan even opnieuw. Heb je alleen de inhoud van tegels veranderd, dan is dat niet nodig. Tot je op Opslaan tikt, verandert er niets. Sluit je met de X zonder op te slaan, dan vraagt de Toon eerst wat je wilt.

![Tegel toevoegen](handleiding/13b-tegel-toevoegen.png)

### Voorbeeldpagina's

Wil je niet zelf puzzelen, begin dan met een voorbeeld. Kies onderaan een pagina en tik op **Voorbeeldpagina's...**: op een lege pagina staat die knop in het midden, anders vind je hem bij **+ Tegel**. Er zijn zes onderwerpen: **Ochtend**, **Weer**, **Energie**, **Huis**, **Camera's** en **Rust**. Elk voorbeeld zie je als een klein plaatje van de hele pagina, met je eigen gegevens.

![Voorbeeldpagina's](handleiding/13d-voorbeeldpaginas.png)

- De Toon gebruikt alleen tegels die bij jou iets laten zien. Heb je bijvoorbeeld geen afvalkalender ingesteld, dan komt er een andere tegel op die plek. Camera's staat er alleen bij als je een camera hebt ingesteld.
- Tik op een voorbeeld en de tegels staan op de pagina, in plaats van wat er stond. Daarna pas je alles zelf aan: verplaatsen, groter maken, weghalen.
- Bevalt het niet? Tik op **Ongedaan maken** en alles is weer zoals het was. Dat geldt ook voor **Vul lege plekken**. Tot je op **Opslaan** tikt, verandert er niets op het scherm.

![De grootte van een nieuwe tegel kiezen](handleiding/13c-tegel-grootte.png)

**Tegeltypes:**

| Type | Wat het toont |
|---|---|
| Klok / Datum | De tijd, met de datum eronder. Hoe groter de tegel, hoe groter de tijd. De datum staat voluit (Woensdag 30 december) als dat past, anders kort (wo 30 dec). Met **Dunne letters** aan is de tijd dun, net als de temperatuur. |
| Thermostaat | Temperatuur, programma-knoppen, + en − |
| Thermostaat (rond) | Dezelfde draaiknop als op het thermostaatscherm: groot de ingestelde temperatuur, eronder hoe warm het in huis is. Verslepen doe je met het witte bolletje. Maak de tegel breder of hoger, dan komen Comfort / Thuis / Slapen / Weg ernaast of eronder; op een brede tegel ook met hun temperatuur. Tik in het midden voor het thermostaatscherm. Loopt er een **vakantie**, dan komt er een oranje balk over de standen met "Weg" en de temperatuur van Weg, wanneer je terug bent, en **Stoppen...**. De **-** en **+** zijn dan gedimd en doen niets. Een tik ergens op de tegel, ook op **Stoppen...**, opent het thermostaatscherm: daar stop je de vakantie. Loopt er een **boost**, dan staat er onder het getal een oranje "Boost 40 min" en is de stand waarop hij loopt oranje met een bliksem. Tik je op **-** of **+** of kies je een stand, dan stopt de boost en geldt de nieuwe temperatuur, tot de volgende wissel van het programma (in Handmatig: tot je weer iets verandert). |
| Weer | Verwachting per 3 uur of per dag |
| Weer nu | Buitentemperatuur met weericoon, in de grootte van de klok |
| Neerslag | Buienradar-grafiek voor de komende 3 uur. De knop rechtsboven (**24u** of **3u**) wisselt naar de andere periode |
| Radar | De regenradar van Buienradar. Of hij beweegt, kies je bij [Weer](#6-weer) |
| Nieuws (ticker) / Nieuws (overzicht) | Lopende nieuwskoppen of een lijst met koppen |
| Agenda | De eerstvolgende afspraken |
| Energie, Water, Ventilatie, Familie, Afval | Zoals op het standaard hoofdscherm |
| Lampen en scenes | Tot 8 apparaten uit elk systeem: lampen en stekkers met aan/uit (en schuifjes waar ze passen), Homey flows en Home Assistant-scènes met een knop **START** (heette eerder Apparaten) |
| HA-favorieten | Tot 6 apparaten uit Home Assistant. Je kiest ze met de knop **Home** in **Instellingen → Home Assistant → Apparaten → Apparaten beheren...** |
| Energiestroom | Hoe de stroom loopt tussen het net, de zonnepanelen, je huis en de batterij. Een tik opent het grote scherm |
| Slimme stekker | Een Z-Wave- of HomeWizard-stekker aan/uit met vermogen |
| Binnenklimaat | Luchtvochtigheid, CO2 en TVOC (alleen Toon 2). CO2 en TVOC staan er alleen als de Toon ze meet of via [MQTT](SENSOR-INPUT.md) krijgt; onder ReToon zie je daarom meestal alleen de luchtvochtigheid |
| Klok Studio | Een analoge klok met een wijzerplaat naar keuze |
| Homey flows | Knoppen die een Homey-flow starten |
| WiFi QR | QR-code waarmee bezoek op je (gast)WiFi komt |
| Camera, Camera 2, 3 en 4 | Het beeld van een camera, steeds ververst. Een tik toont hem op het hele scherm. Zie [Camera's](#cameras) |
| Sonos | Bediening van een Sonos-speler (app uit de Marktplaats) |
| Integratie | Een vrij te koppelen tegel, zie [hoofdstuk 10](#10-integratie-tegels-en-de-marktplaats) |

### Wat een tegel laat zien

Tik bovenaan op **Inhoud** en dan op een tegel. De tegels met een grijze naam (klok, thermostaat, nieuws, weer, ...) hebben een vaste inhoud. Bij een **Integratie**-tegel en bij **Energie, Familie, Ventilatie en Water** kies je rechts wat hij laat zien. Die laatste vier tonen op elke pagina hetzelfde.

![Inhoud van een tegel](handleiding/30-inst-tegels.png)

- **Vast:** één ding, uit de lijst eronder.
- **Wisselen:** vink aan welke dingen om de beurt getoond worden (A-Z, geen maximum) en kies hoe lang elk blijft staan. Elke tegel kan zijn eigen set hebben. Een tegel die wisselt heeft stipjes, hier en op het hoofdscherm (de stip van de inhoud die je ziet is wit). Raak je het scherm aan, dan staan alle wisselende tegels 20 seconden stil op wat je zag (de stippen zijn dan oranje); zo verandert een tegel niet onder je vinger.
- **Home Assistant..., Domoticz... en Homey...:** kies een apparaat voor de tegel; **Ontkoppel** haalt het er weer af. Zie [hoofdstuk 10](#een-integratie-tegel-koppelen), ook voor de **kleur bij aan of uit**.
- **Andere tegel...:** zet een andere soort tegel op deze plek.

---

## 4. Het dimscherm

Na een tijdje zonder aanraking dimt de Toon. Je ziet dan een rustig scherm met grote cijfers. Tik op het scherm om terug te gaan.

![Dimscherm](handleiding/03-dimscherm.png)

### Je eigen dimscherm

Met **Instellingen → Weergave → Tegelindeling → Dimscherm** (onderaan) stel je het dimscherm net als het hoofdscherm in met blokken. Bij **Inhoud** kies je wat een blok Integratie laat zien. Met **+ Tegel** voeg je een blok toe, met **Gebruik standaard** zet je de standaardindeling terug. De blokken zijn:
- Klok, Datum, Klok Studio
- Thermostaat, Thermostaat (rond), Ketel
- Weer nu, Weer strip, Neerslag, Radar
- Afval, Familie, Ventilatie, Agenda
- Stroom, Gas, Stroom dag, Zon, Zon vandaag, Water vandaag
- Stroomprijs (met een dynamisch stroomcontract): de prijs van nu, een balk per uur voor de komende uren en wanneer stroom het goedkoopst is. Groen is goedkoop, oranje is duur. De prijzen van morgen komen rond 13:00 uur. Een breder blok laat meer uren zien. Dit blok staat pas bij **+ Tegel** als je je [dynamische contract](#7-statistieken) hebt ingesteld.
- Binnenklimaat, en tot vier keer Integratie (een app of apparaat naar keuze)

![Dim indeling](handleiding/14-dim-indeling.png)

![Eigen dimscherm](handleiding/04-dimscherm-grid.png)

### Een foto achter het dimscherm

Zet een foto achter de klok: dieren, natuur, de ruimte, een beroemd schilderij, of een foto van jezelf. Standaard staat er geen foto.

![Dimscherm met een foto](handleiding/31-dimscherm-foto.jpg)

1. Open **Instellingen → Weergave → Scherm**, tabblad **Dimscherm**, en tik bij **Foto achter het dimscherm** op **Wijzigen**.
2. De foto's staan per onderwerp in tabbladen: **Dieren**, **Natuur**, **Aarde**, **Ruimte** en **Kunst**. Tik op een foto. De Toon haalt hem op en zet hem meteen klaar. In het eerste tabblad, **Mijn keuze**, staan de foto die je gekozen hebt, **Geen** en **Eigen foto...** De foto's komen van onder andere NASA en NOAA en zijn vrij te gebruiken.
3. Vind je de foto te licht of te donker? Kies bij **Helderheid van de foto** Donker, Normaal of Licht. De Toon maakt elke foto donkerder, zodat je de klok goed kunt lezen.

**Je eigen foto:** tik in het tabblad **Mijn keuze** op **Eigen foto...** en scan de QR-code met je telefoon, of open `http://<toon>:10081/foto` op je computer. Kies een foto, versleep hem of maak hem groter tot hij goed staat, en tik op **Naar de Toon sturen**. De foto gaat rechtstreeks naar je Toon en blijft daar. Met **Verwijderen** op dezelfde pagina haal je hem weer weg. De grootte van je foto maakt niet uit: de pagina maakt hem passend voor het scherm van je Toon. Een liggende foto past het best.

**Foto's wisselen:** zet in het tabblad **Mijn keuze** **Foto's wisselen** aan en tik in de andere tabbladen op alle foto's die je wilt zien, hoogstens 10. In **Mijn keuze** zie je ze bij elkaar. Je eigen foto kan erbij. Kies ernaast hoe vaak de foto wisselt: elke 15 minuten, elk uur of elke dag. Nog een tik haalt een foto weer weg. De gekozen foto's staan op je Toon, dus wisselen werkt ook zonder internet.

**Een andere foto na zonsondergang:** zet **Andere foto na zonsondergang** aan en kies daarnaast bij **Foto na zonsondergang** een tweede foto, bijvoorbeeld Europa bij nacht. Kies je daar **Geen**, dan is het dimscherm 's avonds en 's nachts zwart. De Toon wisselt vanzelf bij zonsondergang en zonsopkomst, ook zonder internet. Ook hier kun je foto's laten wisselen. Wil je dag en nacht dezelfde foto, laat de schakelaar dan uit.

De foto staat alleen achter het dimscherm, niet achter het hoofdscherm. Staat het scherm bij Slapen of Weg helemaal uit, dan zie je ook geen foto. Met **Ook op dimscherm** (Kleurthema) schijnt de foto door de gekleurde vlakken heen.

![Achtergrond kiezen](handleiding/30-inst-achtergrond.jpg)

### Scherm en dimmen instellen (Instellingen → Weergave → Scherm)

Het venster heeft vijf tabbladen.

**Uiterlijk**
- **Kleurthema:** Licht, Blauw, Donker of Kleurrijk. Met **Ook op dimscherm** krijgt het dimscherm dezelfde kleuren (behalve bij Licht).
- **Taal / Language:** Nederlands of Engels.
- **Kleur temperatuur:** de kleur van de grote temperatuur van de **Thermostaat** en van **Weer nu**, op het hoofdscherm en op het dimscherm. **Standaard** volgt het kleurthema. Een keuze wordt meteen bewaard en is binnen een paar seconden te zien.

![Scherm, tabblad Uiterlijk](handleiding/30-inst-scherm.png)

**Dimmen**
- **Automatisch dimmen bij inactiviteit** en de **wachttijd**.
- **Terug naar start bij inactiviteit:** een ander scherm dat je open laat staan, gaat na de gekozen tijd terug naar het hoofdscherm.
- **Helderheid actief** en **Helderheid gedimd**. Met **Volg omgevingslicht** past het actieve scherm zich aan het licht in de kamer aan (alleen Toon 2).

![Scherm, tabblad Dimmen](handleiding/30-inst-scherm-dimmen.png)

**Dimscherm**
- **Altijd uit:** het scherm gaat helemaal uit in plaats van te dimmen, in elk programma en ook bij handmatig. Je ziet het dimscherm dan nooit.
- **Uit bij Slapen en Weg:** alleen in de programma's Slapen en Weg gaat het scherm helemaal uit.
- **Envelop bij nieuwe berichten:** laat rechtsboven zien hoeveel berichten je nog niet gelezen hebt.
- **Dunne letters:** een dunnere letter voor de klok en de temperatuur.
- **Getallen in het midden:** de cijfers van de klok en de temperatuur staan precies in het midden. Staat dit uit, dan blijft de dubbele punt of de komma in het midden.
- **Nachttemperatuur in voorspelling**, bijvoorbeeld "22°/12°".
- **Foto achter het dimscherm**, **Helderheid van de foto** en **Andere foto na zonsondergang:** zie [Een foto achter het dimscherm](#een-foto-achter-het-dimscherm).

![Scherm, tabblad Dimscherm](handleiding/30-inst-scherm-dimscherm.png)

**Verbruik**
- **Verbruiksbalken op dimscherm:** drie balken voor stroom nu, gas en stroom vandaag. Met **Balken verticaal** staan ze rechtop, zoals bij de originele Toon.
  - **Lever je terug**, dan is stroom nu groen en staat er een min voor.
  - **Zon vandaag** en **Water vandaag** voeg je toe met **+ Tegel** in de indeling van het dimscherm.
  - **Streepje voor het gemiddelde:** zet een wit streepje op de balken van vandaag, bij wat je per dag gemiddeld verbruikte in de laatste twee weken. Het staat uit tot je het aanzet, en het komt er na drie dagen met meterstanden. Is het gemiddelde meer dan de volle balk die je bij Schalen koos, dan past er meer op de balk.
  - Een volle balk van zon en water is twee keer het gemiddelde per dag; het streepje staat daar dus altijd in het midden.
- **Uurbalken in de Energie-tegel**, **Totaal vandaag: huis en zon** en **Aan/uit-sprongen in het verbruik** horen bij de Energie-tegel op het [hoofdscherm](#2-het-hoofdscherm). Met de sprongen laat de tegel even zien hoeveel het verbruik verandert als er iets aan of uit gaat, bijvoorbeeld "~120 W AAN".

![Scherm, tabblad Verbruik](handleiding/30-inst-scherm-verbruik.png)

**Schalen:** wanneer een verbruiksbalk vol is.
- **Elektra aansluiting:** de grootte van je aansluiting.
- **Volle balk stroom nu:** Aansluiting, of 2 tot 6 kW. De balk kleurt oranje vanaf 60 % en rood vanaf 85 % van een volle balk. Staat hij op **Aansluiting**, dan zie je gewoon verbruik nauwelijks: kies dan bijvoorbeeld **3 kW**. Een frietpan van 2.200 W vult de balk dan grotendeels en kleurt hem oranje; vanaf ongeveer 2.550 W wordt hij rood, zoals bij de originele Toon.
- **Volle balk stroom dagtotaal:** 5 tot 100 kWh.
- **Volle balk gas dagtotaal:** 3 tot 30 m³, standaard 5 m³. In de winter gebruiken veel huizen meer dan 5 m³ gas per dag; kies dan een hogere waarde, anders staat de gasbalk al halverwege de dag vol.

![Scherm, tabblad Schalen](handleiding/30-inst-scherm-schalen.png)

Het weer en het afval op het dimscherm stel je in bij [Weer](#6-weer) en [Afval](#afval).

### Klok Studio instellen (Instellingen → Apps → Klok Studio)

Klok Studio is een klok met een wijzerplaat naar keuze, voor een tegel op het thuisscherm en voor het dimscherm. Bovenin kies je **Thuistegel** of **Dimscherm**: elk heeft eigen instellingen.

- **Wijzerplaat:** Auto, Klassiek, Minimaal, Vierkant, LED, Gestapeld, Digitaal of Agenda.
- **Kleurthema:** Blauw, Paars, Wit, Rood of Groen kleurt de hele klok.
- **Grootte en vorm:** Schaal en Afronding.
- **Opties:** Seconden, Datum en 12-uurs. Daaronder de **Titel**: zet de schakelaar aan en tik op het veld om de tekst boven de klok te typen.
- **Eigen kleuren...:** losse kleuren, bijvoorbeeld een rode secondewijzer. Kies je daarna een ander thema, dan vervallen de losse kleuren.
- **Meer groottes tonen...:** de klok in alle groottes van de tegel, om te zien hoe elke versie eruitziet.

Wat je verandert zie je meteen in het voorbeeld en op de tegel. Met **Opslaan** bewaar je het. Sluit je met de X zonder opslaan, dan vraagt de Toon: **Oude klok behouden**, **Verder bewerken** of **Nieuwe klok opslaan**.

---

## 5. Thermostaat, programma en ketel

### Het thermostaatscherm

Tik op de temperatuur op het hoofdscherm, of kies **Instellingen → Thermostaat & energie → Thermostaat**.

![Thermostaat](handleiding/05-thermostaat.png)

Hier zie je:
- **De ring:** de kamertemperatuur groot, de gewenste temperatuur ("Streef") eronder. Sleep de knop of kies **-** en **+** om de gewenste temperatuur te veranderen. Dat gaat per halve graad; per tiende of per hele graad kan ook (Instellingen → Ketel → Comfort). De ring begint bij die knoppen. Dan wisselen de twee getallen in twee stappen (eerst de groottes, dan de plaatsen): het grote getal is even de gewenste temperatuur (lichtblauw) en de kamertemperatuur staat eronder; na drie seconden wisselen ze terug.
- **De ketelstatus** bij de ring: een vlam met het percentage modulatie (verwarmen), een rode kraan (warm water), een blauwe kraan (er loopt koud water), "Voorverwarmen", "Ketel rust", of een rood kruis als de ketel niet antwoordt.
- **Programma** (het weekschema loopt) of **Handmatig**, en daaronder de vier standen Comfort, Thuis, Slapen en Weg met hun temperatuur. Tik op een stand om hem te kiezen. Met het **potlood** verander je de temperatuur van die stand; **Behoud** laat hem staan, **Opslaan** bewaart de nieuwe. Ook in **Handmatig** kun je een stand kiezen: de Toon houdt dan die temperatuur vast, zonder het weekschema. Ga je van **Programma** naar **Handmatig**, dan blijft de stand die liep geselecteerd. Loopt er een **vakantie**, dan zijn Programma, Handmatig en de standen grijs: zet de vakantie eerst uit.
- **Boost +1.0° voor 1 uur:** een tik start hem. De balk wordt oranje en zegt tot hoe laat de boost loopt en waar de Toon daarna naar terug gaat (het programma, een vastgehouden stand of je eigen temperatuur). **Stop** stopt hem eerder. Tik je op het thermostaatscherm of op een tegel op **-** of **+**, of kies je een stand, dan stopt de boost ook. De nieuwe temperatuur geldt dan tot de volgende wissel van het programma, of in **Handmatig** tot je weer iets verandert.
- **Vakantie...** opent een kalender (loopt er al een vakantie, dan staat er "Vakantie wijzigen..." en toont de oranje balk erboven de vakantie met **Stop**): kies de dag en het uur waarop je terug bent (tot maximaal 60 dagen vooruit). Tot die tijd staat de Toon op Weg, daarna volgt hij weer het programma.
- **Ketel...** laat de waterdruk (groen in orde, oranje bijna te laag of wat hoog, rood te laag of te hoog; de druk stijgt als de ketel brandt, daarom kijkt de Toon naar de laagste druk van het afgelopen etmaal, "in rust"), de aanvoer- en retourtemperatuur en wat de Toon aan de ketel vraagt. Met een OTGW staat er ook **Alle velden**: één pagina met Status (vlam, CV, warm water), Meldingen (één groene regel als er niets is), Tellers (starts en uren van brander en pompen, alleen als de ketel ze geeft), Temperaturen en Druk en modulatie. Wat FreeToon niet kent staat achter de knop **Overig (n)**. De Toon leest de OTGW via API v2 (firmware 1.2.0 en nieuwer) en valt terug op v1 en v0 voor oudere firmware.
- **Weekschema:** de dag als balk met een streepje bij nu, de volgende wissel uit het schema ("Om 23:00 op Slapen"), en **Aanpassen** voor het weekschema. Staat **Handmatig** aan, dan staat er "WEEKSCHEMA UIT", is de balk gestreept en grijs en zegt de kaart "Handmatig aan, het schema wacht". **Aanpassen** werkt dan nog. Loopt er een vakantie, dan is de balk ook gestreept en staat er wanneer het schema terugkomt ("7 januari 17:00 op Comfort").
- **Vandaag/morgen als...:** het dagprogramma van een andere dag, bijvoorbeeld zaterdag op een feestdag of zondag als je thuiswerkt. Kies de knop onder het dial, kies **Vandaag**, **Morgen** of **Vandaag en morgen** en tik de dag aan waarvan je het programma wilt; **Opslaan** zet het aan. De balk van elke dag laat zien wanneer welke stand loopt, met de letters **C** (Comfort), **T** (Thuis), **S** (Slapen) en **W** (Weg). Er loopt maar één keuze tegelijk: een nieuwe keuze vervangt de oude. Je eigen dag is grijs; staat er een keuze aan, dan is hij te kiezen als *(gewoon)* en zet **Opslaan** de keuze uit. De knop wordt amber met wat er loopt ("Morgen als zondag, stopt di 00:00"). Loopt "vandaag als" al, dan staat dat in de balk onder het dial met **Stop nu**; de thermostaat (- +, stand, Programma/Handmatig, Boost) is dan grijs. Om middernacht na de laatste dag gaat het gewone programma weer verder; je weekschema zelf verandert niet. Het weekschemakaartje toont twee balken (vandaag, morgen); de balk die een andere dag volgt heeft een amber kader. Werkt alleen als de thermostaat op **Programma** staat; niet tijdens een vakantie. Verander je de thermostaat van buiten dit scherm (de app, de webpagina), dan stopt een lopende "vandaag als". De laatste dagkeuze staat de volgende keer al aangevinkt (tot de Toon opnieuw start). Het slim opwarmen van de ketel voor een schakelmoment werkt op die dag niet.

![Dagprogramma](handleiding/05b-dagprogramma.png)

### Programma (weekschema)

Via **Aanpassen** op het thermostaatscherm of **Instellingen → Thermostaat & energie → Weekschema**. Per dag zie je de blokken Comfort / Thuis / Slapen / Weg.
- **Wijzig:** een schakelpunt aanpassen.
- **+ Schakelpunt:** een schakelpunt toevoegen.
- **Kopieer dag:** neemt de schakelpunten van deze dag over op andere dagen, bijvoorbeeld alle werkdagen.
- **Voorverwarmen** (rechtsboven): de Toon begint op tijd met stoken, zodat het bij het begin van een blok al warm is. De Toon leert zelf hoe snel je huis opwarmt.

![Weekschema](handleiding/06-programma.png)

### Ketel

**Instellingen → Thermostaat & energie → Ketel** heeft drie tabbladen:
- **Verbinding:** hoe de Toon met de ketel praat. Normaal is dat de **Toon-keteladapter**, het kastje bij de ketel. Heb je een OpenTherm Gateway, kies dan **OTGW-kastje (experimenteel)**. De controle loopt vanzelf; **Toepassen** zet de keuze aan. Zegt de controle **Poort 25238 staat uit**, zet dan in de instellingen van het OTGW-kastje "Legacy: enable otmonitor TCP port 25238" aan (OTGW-firmware 1.5 en nieuwer): via die poort krijgt de ketel zijn opdrachten.
- **Regeling:** **OpenTherm** of **Aan/Uit**. Een tik op de andere keuze toont eerst een uitleg; met **Gebruik ...** gaat het naar de ketel. Werkt de verwarming daarna niet goed, zet het dan terug. Met een OTGW is het altijd OpenTherm. Onder **Maximale watertemperatuur** kies je **Standaard** (maximaal 90°, opwarmen maximaal 3° per uur) of **Aangepast**. Ga je van **Aangepast** terug naar **Standaard**, dan vraagt de Toon eerst of je eigen waarden weg mogen.
- **Comfort:** **Voorverwarmen** (de Toon begint eerder met stoken, zodat het op tijd warm is) en **Door Toon gemeten temperatuur corrigeren**. Met de schakelaar aan zet je met - en + (0,1° per tik) de gemeten temperatuur hoger of lager. Rechts zie je wat de Toon meet en wat het scherm toont. Het is dezelfde instelling als in de Eneco-interface. Onderaan kies je bij **Thermostaat: stap van - en +** hoeveel de gewenste temperatuur per tik verandert: **0,1°**, **0,5°** (standaard) of **1°**. Dat geldt voor de tegels, het thermostaatscherm en het slepen van de ring, op deze Toon. Een tik gaat naar de volgende hele stap: met 1° wordt 20,5 dus 21 of 20.

![Ketel](handleiding/30-inst-ketel.png)

De **Toon-meteradapter** staat bij **Instellingen → Thermostaat & energie → Stroom en gas**.

### Ketel via een andere Toon

Heb je twee Toons en hangt de ketel aan de Toon in een andere ruimte? Dan bepaalt deze Toon wanneer er gestookt wordt. Open op allebei de Toons **Instellingen → Systeem → Ketel via Toon** en zet **Inschakelen** aan:
- **Op de Toon in de kamer:** kies **Kamer-Toon** en vul het IP-adres van de andere Toon in, met het aan- en uit-setpoint. Als er gestookt moet worden, zet deze Toon de andere op het aan-setpoint, en anders op het uit-setpoint.
- **Op de Toon met de ketel:** kies **Ketel-Toon**. Welk IP-adres je waar invult, staat in het venster.

![Ketel via Toon](handleiding/30-inst-ketel-via-toon.png)

---

## 6. Weer

Tik op de weersverwachting op het hoofdscherm. Je ziet de Buienradar-kaart (Radar, 3 uur, 24 uur) en de verwachting per 3 uur. **14 dagen** toont een grafiek voor de komende twee weken; tik op een dag voor de details.

![Weer](handleiding/08-weer.png)

**Instellingen → Apps → Weer** heeft twee tabbladen.

**Tonen**
- **Weer tonen:** het weer op het dimscherm, met of zonder **Plaats tonen**.
- **5-daagse verwachting** in plaats van per 3 uur.
- **Gevoelstemperatuur** in plaats van de gemeten temperatuur.
- **Radar op het hoofdscherm** en **Radar op het dimscherm:** voor de tegel en het blok Radar. **Stil** toont het laatste beeld, **Beweegt** speelt de radar steeds af, **Bij regen** alleen als er binnen twee uur regen verwacht wordt.

![Weer, tabblad Tonen](handleiding/30-inst-weer.png)

**Plaats:** typ je plaats en kies **Zoeken**. De Toon vult het Buienradar-id, de breedtegraad en de lengtegraad in; je kunt ze ook zelf invullen. **Toepassen** bewaart ze.

![Weer, tabblad Plaats](handleiding/30-inst-weer-plaats.png)

---

## 7. Statistieken

Tik op de Energie- of Water-tegel, of kies **Instellingen → Energie**.

![Statistieken nu](handleiding/09-statistieken-nu.png)

**Tabbladen:**
- **Bovenaan:** Elektriciteit, Zon, Gas, Water, CV bar en Stekkers (als je slimme stekkers hebt).
- **Periodes:**
  - **Nu:** het laatste uur per 5 minuten.
  - **Uren, Dagen, Weken, Maanden, Jaren.**
  - **Dit jaar:** zie hieronder.

**Gebruik:**
- **Pijltjes:** ga terug in de tijd.
- **Op een staaf tikken:** toont de precieze waarde.
- **Teruglevering:** bij Elektriciteit zie je die als groene staven onder de nullijn.
- **Lijn** (bij Elektriciteit en Zon, periode **Uren**): het vermogen per 5 minuten als grafiek in plaats van staven, tot 30 dagen terug. Tik in de grafiek voor het tijdstip en de waarde; nog een keer tikken haalt het weg.

**Lijn met zonnepanelen.** Bij Elektriciteit zie je dan wat je huis zelf verbruikt, samen met de zon:
- **Paars:** stroom die je van het net kocht.
- **Oranje vlak:** stroom van de zon die je huis zelf gebruikte. Paars en oranje samen is het verbruik van je huis.
- **Oranje lijn:** de opwek. De ruimte tussen het vlak en de lijn ging terug naar het net.
- **Links onderaan:** de totalen van die 24 uur, en hoeveel van de zon je zelf gebruikte.
- Zonder zonnepanelen, met een thuisbatterij (gekozen bij Energiestroom) of met een meter die de teruglevering niet meet, blijft de grafiek zoals hij was: het net omhoog en de teruglevering omlaag.
- Heb je een HomeWizard- of ESPHome-meter, of komt de stroom uit Home Assistant? Dagen van voor versie 1.0.50 zijn minder precies: toen bewaarde FreeToon per 5 minuten één meting in plaats van het gemiddelde.
- **Euro:** rekent om naar geld. Tik op de tarieven om ze aan te passen.
  - **Dynamisch contract:** zet in hetzelfde venster **Dynamisch stroom- of gascontract** aan. Dan rekent FreeToon met de echte uurprijzen.
- **Meterstanden:** toont de huidige standen van je meters.

![Maanden](handleiding/10-statistieken-maanden.png)

### Dit jaar

**Dit jaar** zet januari tot en met december van dit jaar naast hetzelfde maand van vorig jaar:
- **Grijze staven:** vorig jaar.
- **Gekleurde staven:** dit jaar.
- **Doorzichtige staven:** de **verwachting** voor de maanden die nog komen. Dat is vorig jaar maal je trend dit jaar: verbruik je tot nu toe 5% meer, dan rekent hij voor december 5% meer dan vorig december.
- **De lopende maand:** heeft een doorzichtig verlengstuk tot het verwachte maandtotaal.
- **Links:** het totaal tot nu toe, dezelfde periode vorig jaar (met het verschil) en de verwachting voor het hele jaar.
- **Pijltje naar links:** eerdere jaren, bijvoorbeeld 2025 tegenover 2024.

![Dit jaar](handleiding/11-statistieken-ditjaar.png)

![Dit jaar met waarde](handleiding/12-statistieken-tip.png)

### Gas per graaddag: is je huis zuiniger geworden?

In een zachte winter gebruik je vanzelf minder gas, ook als er in huis niets veranderd is. Met **Gas → Per graaddag** telt het weer niet meer mee. Je ziet hoeveel gas je huis gebruikt voor elke graad dat het buiten kouder is dan 18°, per dag. **Lager is zuiniger.** Zo zie je of isolatie, een andere ketelinstelling of een graadje lager echt helpt.

![Gas per graaddag](handleiding/12b-statistieken-graaddag.png)

- **Deze winter:** oktober t/m april, met deze winter in kleur naast de vorige in grijs. Met het pijltje ga je een winter terug.
- **Winters:** één staaf per winter. De winter die nog loopt is doorzichtig.
- **Links:** het getal tot nu toe, en dat van de vorige winter **over dezelfde dagen**. Daaronder staat het verschil:
  - **"17% zuiniger"** of **"13% minder zuinig"**, vanaf 10% verschil.
  - **"Ongeveer gelijk"** bij minder dan 10%. Zon, wind, logés of een week weg maken al zoveel verschil.
  - **"Vergelijken kan na 8 weken"** in het begin van de winter: dan zegt het nog te weinig.
- **Op een staaf tikken:** toont de getallen erachter.
- **Het vraagteken:** legt uit wat je ziet.

Goed om te weten:
- **Warm water en koken** zijn eraf gehaald. De Toon neemt daarvoor je verbruik per dag in juli en augustus.
- **De buitentemperatuur** komt van het KNMI-weerstation dat het dichtst bij je plaats ligt (**Instellingen → Weer**); de naam staat links. De Toon haalt de temperaturen pas op als je dit scherm opent. Ze lopen ongeveer twee dagen achter.
- **Je eerdere winters** staan er meteen in, zover je gasgeschiedenis teruggaat.

### Sluipverbruik: wat gebruikt je huis als iedereen slaapt?

Koelkast, modem, televisie op stand-by: ook 's nachts gebruikt je huis stroom, elk uur van het jaar. Met **Elektriciteit → Sluipverbruik** zie je hoeveel dat is. De Toon neemt van elke nacht het zuinigste uur tussen 0 en 6 uur (met zonnepanelen tussen 0 en 5 uur).

![Sluipverbruik](handleiding/12c-statistieken-sluipverbruik.png)

- **Nachten:** één staaf per nacht. De stippellijn is wat **normaal** is voor jouw huis. Met het pijltje ga je 30 nachten terug.
- **Dit jaar:** elke maand naast dezelfde maand van vorig jaar.
- **Links:** de afgelopen nacht in watt, wat dat ongeveer per jaar kost, wat normaal is, en het verschil. Bijvoorbeeld **"42% meer, sinds 22 dec"**.
- **Op een staaf tikken:** toont de waarde. Een nacht zonder staaf is niet gemeten.

**De Toon waarschuwt je** met een bericht als je huis 's nachts ineens meer gebruikt: *"Je huis gebruikt 's nachts 40 W meer dan normaal, sinds 22 december. Staat er iets aan?"* Tik op het bericht om de grafiek te zien.
- Het bericht komt als het **vier nachten achter elkaar** meer dan 15% en 25 watt boven normaal is. Ook een kleinere stijging (vanaf 10%) die een paar weken blijft, meldt hij.
- Je krijgt het hooguit eens per vier weken. Is het weer normaal, dan verdwijnt het bericht vanzelf.
- Uitzetten kan bij **Instellingen → Meldingen → Als het sluipverbruik stijgt**.
- Heb je een **tweede Toon als client**, dan zet je het bericht aan of uit op de hoofd-Toon. Het bericht staat op allebei de Toons in **Berichten**.

Goed om te weten:
- **Je eerdere jaren** staan er meteen in, zover de geschiedenis van je meter teruggaat (hooguit vijf jaar). Is je meter nieuw, dan weet de Toon na drie weken wat normaal is.
- **Laad je 's nachts een auto, of heb je een warmtepomp of thuisbatterij,** dan klopt het minder. Zet het bericht dan uit als het je niet helpt.
- **Hybride warmtepomp:** het getal gaat alleen over het gas, niet over de stroom van de warmtepomp.
- **Zonder gasmeter** of met stadsverwarming is er niets te zien.

Bron van de temperaturen: KNMI (CC BY 4.0).

---

## 8. Apparaten: lampen, stekkers en zonwering

De **bliksem-knop** rechtsboven (of naar rechts vegen op het hoofdscherm) opent **Apparaten**: alle lampen, stekkers en zonwering uit al je koppelingen in één lijst, per ruimte.

![Apparaten](handleiding/15-apparaten.png)

**Waar de apparaten vandaan komen:**

| Bron | Instellen via |
|---|---|
| Home Assistant | Instellingen → Home Assistant (IP-adres + Long-Lived Access Token), daarna op het tabblad **Apparaten** de knop **Apparaten beheren...** |
| Homey | Instellingen → Homey (IP-adres + API-sleutel) |
| Domoticz | Instellingen → Domoticz (host, eventueel gebruiker en wachtwoord). Tip: maak in Domoticz een gebruiker die alleen de apparaten deelt die je op de Toon wilt (Setup > Users > Set Devices); dan blijft de lijst op de Toon kort. |
| Philips Hue | Instellingen → Philips Hue: vul het IP-adres van de bridge in, druk op de knop op de bridge en kies binnen 30 seconden **Koppelen** |
| Z-Wave (ingebouwd in de Toon) | Instellingen → Z-Wave: toevoegen met **Nieuw apparaat**, hernoemen en verwijderen. Op het tabblad **Netwerk** koppel je een repeater (**Repeater koppelen**) en test je de verbinding met de meteradapter (goed vanaf 3 van 10) |
| HomeWizard-stekkers | Instellingen → **Stekkers** (tot 4, met IP-adres en naam). Voeg toe met **Stekker toevoegen** |

**Schakelschema.** Bovenin Apparaten staat **Schakelschema**. Daarmee zet je lampen en stekkers op vaste tijden aan of uit, desgewenst met **Willekeurig ±20 min** (handig als je op vakantie bent). Je kunt dit ook in de browser instellen: `http://<toon>:10081/schema`.

**Lampen en scenes-tegel** (heette eerder Apparaten en daarvoor Verlichting). Zet een apparaat op de tegel met de **+** naast het apparaat in het scherm Apparaten; het nummer op die knop is zijn plaats op de tegel, en een tik erop haalt het er weer af. **Ruimtes en zones van Philips Hue** kunnen er ook op, zodat je met één knop een hele kamer schakelt of dimt: open **Philips Hue** (de knop bovenin Apparaten) en tik op de **+** achter de ruimte of zone. Dat kan met meer ruimtes tegelijk. Behalve lampen en stekkers kunnen er ook Homey flows en Home Assistant-scènes en -scripts op: die krijgen een knop **START**. Lang drukken op de tegel opent dezelfde keuze per plaats. Hoeveel apparaten erop passen hangt af van de grootte van de tegel (tot 8).

**Philips Hue-tegel.** Dit is een aparte tegel voor één ruimte, één zone of alle lampen. Hij komt in de plaats van de tegel Energie, Water, Ventilatie of Familie: tik in **Instellingen → Weergave → Tegelindeling → Inhoud** op zo'n tegel, kies *Philips Hue* en kies in de lijst eronder wat hij toont. Lang drukken op de tegel opent hetzelfde scherm. Tot en met versie 1.0.49 koos je die ruimte met de knop **Tegel** in het Hue-scherm; je keuze blijft staan.

![Home Assistant](handleiding/30-inst-home-assistant.png)

![Home Assistant, tabblad Apparaten](handleiding/30-inst-home-assistant-apparaten.png)

### Camera's

Je kunt tot vier camera's op het scherm zetten. Elke camera heeft een eigen tegel met een klein beeld dat steeds ververst; een tik toont die camera op het hele scherm.

![Hoofdscherm met twee camera's](handleiding/16-cameras.png)

**Instellen** doe je in **Instellingen → Smart home → Camera's**, met een tabblad per camera (en op een Toon 1 een tabblad **Hoofdscherm**):

- **Naam:** staat op de tegel, bijvoorbeeld *Voordeur*.
- **Camera in Home Assistant:** kies met de knop een camera uit Home Assistant. **Of het adres** van de camera zelf: een adres dat een foto (JPEG) of een MJPEG-beeld geeft. Is het adres ingevuld, dan gaat dat voor. Voor een camera in go2rtc is `http://<go2rtc>:1984/api/stream.mjpeg?src=<naam>` goed.
- **Nieuw beeld op de tegel:** elke 5, 10 of 30 seconden, elke minuut, of uit (dan staat er alleen een icoon).
- **Eerst starten (als dat nodig is):** sommige camera's, zoals die van Eufy, sturen pas beeld als je erom vraagt. Kies hier de automatisering, het script of de knop in Home Assistant die het beeld start. Bij een tik op de tegel gebeurt dat vanzelf.
- **Ook starten voor de tegel:** laat de Toon de camera ook starten voor het kleine beeld. Doe dat niet bij een camera op een batterij: die raakt er snel leeg van.

![Camera's instellen](handleiding/30-inst-cameras.png)

**Camera-knop (alleen Toon 1):** in het tabblad **Hoofdscherm** zet **Camera-knop tonen** een knop naast de **+** van de thermostaat-tegel. Een tik toont camera 1. Zonder camera komt er geen knop.

![Camera-knop instellen](handleiding/30-inst-cameras-hoofdscherm.png)

**De tegels** zet je neer in **Instellingen → Tegelindeling** met **+ Tegel**: *Camera*, *Camera 2*, *Camera 3* en *Camera 4*. Camera 2 staat pas in die lijst als camera 1 is ingesteld, en zo verder. De tegels mogen op alle drie de pagina's staan.

Goed om te weten:

- **Camera 1 is de camera van de deurbel.** Gaat de deurbel, dan zie je die op het hele scherm. Wat de deurbel laat afgaan, stel je in bij **Home Assistant → Deurbel**.
- **Alleen als je kijkt.** De Toon haalt geen beeld op als het scherm gedimd is of als je een ander scherm open hebt.
- **Geen beeld sinds 20:36:** de camera geeft geen beeld meer. De tegel toont dan het icoon met de tijd van het laatste beeld. Dat gebeurt 10 seconden nadat er een nieuw beeld had moeten zijn. Staat *Ook starten voor de tegel* aan, dan krijgt de camera 30 seconden om weer op gang te komen.
- **Een tijd in het geel** op het beeld: het is ouder dan een minuut (bij "elke minuut": ouder dan twee), bijvoorbeeld omdat het scherm net weer aan is.
- **Nooit beeld?** Alleen gewone (*baseline*) JPEG-beelden werken. H.264, RTSP en HEVC kan de Toon niet zelf tonen; go2rtc of Frigate maakt er JPEG van.

---

## 9. Energie, water en zon koppelen

Stroom en gas, zon en water hebben elk een eigen tegel in **Instellingen → Thermostaat & energie**, onder *Aansluitingen*. **Stekkers** en **Ventilatie** hebben elk een eigen tegel in **Instellingen → Smart home**.

### Stroom en gas

Waar komt je stroom- en gasverbruik vandaan? Dat kies je bij **Stroom en gas**; de tegel toont de meter die je nu gebruikt.
- **Toon-meteradapter:** de standaard Eneco-meteradapter op de slimme meter. Met **Ingangen...** stel je in wat hij uitleest, met de rode prullenbak verwijder je hem. Toevoegen, of overnemen van een oude Toon, gaat met **Meter toevoegen...**. Heb je er meer dan één (bijvoorbeeld ook voor je zonnepanelen), dan staan ze samen achter de knop **Adapters** ([schermafdruk](handleiding/30-inst-adapters.png)).
  Het scherm **Ingangen instellen** heeft een rij per ingang (Stroom, Gas, Zon, Water, Warmte). Onder de naam zie je meteen wat de Toon nu binnenkrijgt, bijvoorbeeld 380 W. Kies per ingang slimme meter, analoog of laser. Bij analoog staat rechts het aantal pulsen (bijvoorbeeld 1000 imp/kWh); kies het potlood om het te veranderen. Een rij die nog niet is opgeslagen zegt **na opslaan**. Na **Opslaan** blijf je op dit scherm en komen de waarden hier binnen; een meterstand kan een paar minuten duren.
- **HomeWizard P1:** voeg hem toe met **Meter toevoegen...** en vul het IP in.
- **ESPHome P1:** een eigen P1-lezer, zoals de SlimmeLezer.
- **Home Assistant:** de sensoren die je in Home Assistant kiest. Is Home Assistant langer dan twee minuten weg, dan staat er **HA offline** op de tegel; geeft alleen de sensor niets door, dan **Geen waarde**. De grafiek van het vermogen heeft dan een gat.

Zet in de HomeWizard Energy-app per apparaat **Lokale API** aan, en geef het apparaat een vast IP-adres in je router.

Elke meter die je toevoegt krijgt een kaart en wordt gelezen. **<meter> voor alles** gebruikt die meter voor stroom nu, meterstand stroom en meterstand gas. Met **Meters mengen...** kies je per waarde een meter, bijvoorbeeld stroom nu uit Home Assistant en de meterstanden van de Toon-adapter. Valt een gekozen meter uit, dan pakt FreeToon geen andere.

Heb je maar één meter, dan gebruikt de Toon die meteen als je hem toevoegt. Staat er op de kaart nog **Gebruiken**, kies dat dan: de Toon neemt dan alles van die meter wat hij geeft. Verwijder je de Toon-meteradapter, dan gaan zijn waarden naar de meter die overblijft. Staat er **Geen meter gekozen** op de tegel Energie, dan is er geen meter voor stroom nu.

Na een wissel begint "vandaag" opnieuw.

Gaat een meterstand naar een andere meter, dan vergelijkt de Toon de twee tellers. Verschillen ze, dan vraagt hij of de grafiek moet aansluiten. De nachten daarna kijkt hij de grafieken na en meldt het als er iets springt. In **Statistieken** zit linksonder **Grafiek nakijken...**.

![Stroom en gas](handleiding/30-inst-stroomgas.png)

### Water

De Toon leest één watermeter.

- **Andere bron...** kiest waar het water vandaan komt: **Automatisch** (een watermeter op de Toon-meteradapter of die van Eneco), een **HomeWizard-watermeter** of een **ToonWater-sensor**. Bij de laatste twee vul je het adres in; met het potlood pas je dat later aan.
- **Toon op tegel** kiest wat de tegel Water laat zien: de meterstand of het verbruik van vandaag in liters.
- **Corrigeren...:** typ in wat je watermeter in huis aangeeft. FreeToon onthoudt het verschil, zodat de stand op de Toon gelijk loopt met je meter.

![Water](handleiding/31-inst-water.png)

### Zon

Elke bron heeft een kaart met wat hij nu levert. Onderaan staat wat de tegel Zon bij elkaar optelt.

- **Bron toevoegen...:** een **HomeWizard kWh-meter** bij de omvormer (en een tweede voor een tweede omvormer), of een **sensor uit Home Assistant**. Een zonnemeter op de Toon-meteradapter staat er vanzelf bij; met **Ingangen...** stel je hem in.
- **Telt mee:** meten twee bronnen dezelfde panelen, zet er dan een uit. Hij wordt nog wel gelezen, maar telt niet mee voor de tegel en de statistieken.

![Zon](handleiding/31-inst-zon.png)

- **Een omvormer direct uitlezen:** installeer de app **Omvormers** uit de Marktplaats. Die ondersteunt onder meer:
  - Enphase, SolarEdge (ook de cloud), Solis en Growatt;
  - Huawei, Hoymiles, Fronius, SMA, Kostal, SAJ, Zeversolar, OpenDTU en SolaX;
  - PVOutput en Domoticz;
  - Modbus en SunSpec.

  Instellen doe je in de browser: `http://<toon>:10081/solar`.
- **Statistieken:** de opbrengst komt in de statistieken onder **Zon**.

### Ventilatie

![Ventilatie](handleiding/30-inst-ventilatie.png)

- **Itho WiFi-module:** NRG-Itho-WiFi. Zet **Inschakelen** aan, vul het IP-adres in en herstart de Toon.
- **Ventilatie via Homey (Shelly):** een ventilatiebox die je met twee relais schakelt, bijvoorbeeld met een Shelly Plus 2PM. Via **Instellen** kies je welke relais Laag en Hoog geven.

---

## 10. Integratie-tegels en de Marktplaats

### Marktplaats

**Instellingen → Marktplaats** toont de apps die je met één tik installeert. Het zijn er meer dan twintig, bijvoorbeeld Home Assistant, Sonos, Omvormers, Verkeer, NS Vertrektijden en Bordspellen.

Links kies je wat je ziet. Er is steeds één keuze tegelijk:
- **Alle apps** of **Geinstalleerd**;
- een categorie: Slim huis, Klimaat & energie, Nieuws & info, Vrije tijd of Geld. **Overige** staat er alleen als een app geen categorie heeft.

Achter elke keuze staat het aantal apps. Kies **Alle apps** om weer alles te zien.

Rechts staat de lijst. Een app met een update staat bovenaan. Per app zie je de naam, de versie en de eerste regel van de uitleg, en twee knoppen:
- **Info...** opent een venster met de hele uitleg, de categorie en wat de app nodig heeft (bijvoorbeeld een nieuwere FreeToon). Daar kun je ook installeren, bijwerken of verwijderen.
- **Installeren**, **Update nu** of **Verwijderen...**, afhankelijk van de app. Een groen vinkje betekent: geïnstalleerd. Twee pijltjes betekenen: er is een update. Tijdens het installeren, bijwerken of verwijderen draait er een wieltje in de knop. **Verwijderen...** vraagt eerst "Verwijder <app>?". Kies **Behoud <app>** om niets te doen.

Rechtsboven staat of de lijst net is opgehaald ("Ophalen..." of "Bijgewerkt vandaag 13:42"). Is er een update, dan staat daar ook **Alles updaten (2)**. De lijst wordt opgehaald als je het scherm opent; een herlaadknop is er niet. Je ziet meteen de lijst van de vorige keer, die daarna wordt vernieuwd. Lukt het ophalen niet, dan blijft die oude lijst staan en zie je "Ophalen mislukt, oude lijst".

**Eigen tegel:** staat dit label bij een app, dan tekent die app zijn eigen tegel, in plaats van de gewone tegel met een naam en een waarde. Je zet hem neer met **Instellingen → Weergave → Tegelindeling → + Tegel**, tab **Apps**. Kan de app ook op het dimscherm, dan kies je eerst **Dimscherm** onderaan en daarna **+ Tegel**. Onder **Info...** staat wat de app kan. Haal je een app weg waarvan de tegel nog op je scherm staat, dan zegt die tegel **"App ontbreekt"**.

Zijn er updates voor je apps, dan staat dat onder de Marktplaats-tegel ("1 app-update(s) beschikbaar").

![Marktplaats](handleiding/30-inst-marketplace.png)

### Een Integratie-tegel koppelen

Tik op een lege Integratie-tegel, of houd een tegel lang ingedrukt. Dan kies je wat de tegel toont:
- **een geïnstalleerde app** (bijvoorbeeld Teletekst of Crypto);
- **Home Assistant:** kies een entiteit. Een lamp of schakelaar zet je dan met een tik aan of uit; een sensor toont de waarde.
- **Domoticz:** kies een apparaat (zelfde werking);
- **WiFi QR-code:** zie hieronder;
- **Ingebouwd:** Energie, Water, Ventilatie, Familie of Agenda.

Je kiest dit in het scherm **Tegelindeling** (ook via **Instellingen → Weergave → Tegelindeling**), met **Inhoud** bovenaan. Daar staat ook hoe je meer dingen om de beurt laat zien, zie [Wat een tegel laat zien](#wat-een-tegel-laat-zien). Je keuze geldt als je op **Opslaan** tikt.

Elke tegel kan ook de **Klok**, **Weer nu** of de **Thermostaat** tonen, in een compacte versie (alleen lezen; een tik opent het scherm daarvan). Een Homey-apparaat laat zijn belangrijkste waarde zien (aan/uit met dimstand, temperatuur, vermogen, open/dicht, ...); een tik zet een schakelaar of lamp aan of uit, of start een scene.

### Kleur bij aan of uit

Zo zie je in één oogopslag of de garagedeur openstaat of een lamp nog brandt. Heeft een Integratie-tegel een Home Assistant-, Domoticz- of Homey-apparaat, dan staan bij **Inhoud** onder de naam van het apparaat drie knoppen:

- **Geen kleur:** de tegel ziet eruit zoals altijd (standaard).
- **Aan = rood:** aan of open is rood, uit of dicht is groen. Handig voor een deur of raam die dicht hoort te zijn.
- **Aan = groen:** andersom.

Met een kleur staat de waarde (Aan, Uit, Open, Dicht) in een gekleurd vlak, en de tegel krijgt een rand in dezelfde kleur. Dat geldt ook voor de **Integratie**-blokken op het dimscherm. Daar kun je er tot vier plaatsen (Instellingen > Weergave > Tegelindeling > **Dimscherm** > **+ Tegel**: "Integratie", daarna "Integratie 2" tot "Integratie 4"), elk met een eigen app of apparaat, en per blok **Alleen tonen als hij aan / open is** aanvinken: dat blok blijft dan leeg zolang de deur dicht is of de lamp uit.

Een kleur werkt bij alles wat aan of uit kan zijn: schakelaars, lampen, deur- en raamsensoren, bewegingsmelders, sloten (open is "aan") en rolluiken of garagedeuren. Een getal, zoals een temperatuur, krijgt geen kleur. De keuze geldt als je op **Opslaan** tikt. Kies je een ander apparaat voor de tegel, dan staat hij weer op **Geen kleur**.

### WiFi QR-code voor bezoek

De WiFi QR-tegel (of een Integratie-tegel met WiFi QR) toont een QR-code. Daarmee komt je bezoek met de camera van de telefoon op je WiFi.
- **Tik op de tegel:** de QR-code verschijnt groot op het scherm. Het **wachtwoord staat er nooit bij**.
- **Netwerk kiezen:** kies **WiFi delen** in **Instellingen → Systeem → WiFi**, of houd de tegel lang ingedrukt (met pincode als die aan staat).
  - **Netwerk van de Toon zelf:** het netwerk waar de Toon op zit.
  - **Een gastnetwerk:** kies het met **Kiezen** uit de lijst en vul het wachtwoord in. Je ziet het daarna alleen als bolletjes. **Test met verbinden** controleert of het wachtwoord klopt; de Toon is dan ongeveer 20 seconden van je eigen netwerk af.

![Gastnetwerk instellen](handleiding/42-wifi-qr.png)

---

## 11. Meldingen en Telegram

### Grote meldingen van buiten

Home Assistant, Homey, Node-RED, een script, MQTT of Telegram kunnen een grote melding op het scherm zetten. Bijvoorbeeld als de deurbel gaat, de wasmachine klaar is of er water lekt.

![Melding](handleiding/40-melding-normaal.png)

![Dringende melding](handleiding/41-melding-urgent.png)

**Prioriteiten:**
- **info** (blauw): alleen als het scherm aan is.
- **normal** (oranje): maakt het scherm wakker en sluit na een minuut.
- **urgent** (rood): maakt het scherm altijd wakker en blijft staan tot je op **OK** tikt.

**Stille uren:** in de stille uren (standaard 23:00–07:00) laat een normale melding een donker scherm met rust.

**Inbox:** elke melding komt ook in de inbox.

**Aanzetten:** in **Instellingen → Meldingen**, met de schakelaar **Van buiten**. Daar staan ook je **sleutel**, de **stille uren** en de knoppen **Testmelding** en **Soorten melding**. De schakelaars **Als het sluipverbruik stijgt** en **Als het maandoverzicht klaar is** horen bij berichten van de Toon zelf: zie [Sluipverbruik](#sluipverbruik-wat-gebruikt-je-huis-als-iedereen-slaapt) en [Maandoverzicht](#maand-maandoverzicht).

![Meldingen](handleiding/30-inst-meldingen.png)

Voorbeelden voor Home Assistant, Homey, MQTT en curl staan in [NOTIFY.md](NOTIFY.md). Het kortst:

```
POST http://<toon>:10081/api/notify
X-FreeToon-Token: <sleutel>
{"title":"Er staat iemand voor de deur","priority":"normal","icon":"door"}
```

### Telegram-bot

Met **Instellingen → Telegram** bedien je de Toon via Telegram:

1. Maak een bot via **@BotFather** in Telegram. Je krijgt dan een bot-token.
2. Scan op de Toon de QR-code op het tabblad **Koppel Bot** en plak het token op je telefoon. Je kunt ook `http://<toon>:10081/telegram` openen, of het token op de Toon typen. Tik op **Opslaan**.
3. Stuur `/start` naar je bot. Keur de chat daarna goed, op de Toon bij **Chats** of op de webpagina.

Een goedgekeurde chat mag de Toon bedienen. Met de schakelaar **Krijgt meldingen** krijgt die chat ook meldingen.

**Commando's:**

| Commando | Wat het doet |
|---|---|
| `/info` | Temperatuur, programma, ketel |
| `/energie` | Verbruik nu en vandaag |
| `/prog_c` `/prog_t` `/prog_s` `/prog_w` | Programma Comfort / Thuis / Slapen / Weg |
| `/auto_a` / `/auto_u` | Weekprogramma aan / uit |
| `/therm_195` | Gewenste temperatuur 19,5 °C (`/therm_20` = 20 °C) |
| `/melding Pizza is er!` | Grote melding op het scherm. De eerste regel is de titel. `/melding_urgent ...` voor dringend. |
| `/zeg Het eten is klaar` | Een Sonos-speaker leest de tekst voor (de kamer van de Sonos-app). `/zeg_alle ...` in alle kamers, `/zeg_Keuken ...` in één kamer, `/zeg 40% ...` met volume 40. |

**Meldingen naar Telegram:** de bot stuurt zelf een bericht bij een ketelstoring, een lage waterdruk (onder 0,8 bar) of als de thermostaat niet bereikbaar is. Per chat zet je dat aan of uit.

![Telegram](handleiding/30-inst-telegram.png)

---

## 12. Agenda, afval, nieuws, familie en animaties

### Agenda

**Instellingen → Apps → Agenda** heeft twee tabbladen.
- **Agenda:** je agenda's, elk met een naam en een kleur. Met **Agenda toevoegen** voeg je er een toe via een link (.ics, bijvoorbeeld van Google Agenda of Outlook) of uit Home Assistant. Gebruikte je eerder de Agenda-app uit de ToonStore, dan kun je de agenda's daaruit overnemen. Het potlood past een agenda aan, de prullenbak verwijdert hem.
- **Meldingen:** een herinnering op de Toon, een aantal minuten voor een afspraak.

Een lange link plak je makkelijker op je telefoon of pc: scan de QR-code, of open `http://<toon>:10081/agenda`.

![Agenda](handleiding/30-inst-agenda.png)

### Afval

**Instellingen → Apps → Afval** heeft drie tabbladen.
- **Afvalkalender:** kies met **Wijzigen** je afvalverwerker en vul in wat hij vraagt, meestal je postcode en huisnummer. Staat hij er niet bij, gebruik dan de link van je eigen kalender (.ics).
- **Mijn bakken:** alle soorten afval uit je eigen kalender, met een schakelaar. Zet uit wat je niet hebt, bijvoorbeeld papier als je geen papierbak hebt. Die bak zie je dan nergens meer: niet op het dimscherm, de tegel Afval, het hoofdscherm, het scherm Afval en de webpagina. Alles staat eerst aan; ook iets nieuws in je kalender, zoals kerstbomen in januari, staat vanzelf aan. Haalt een tweede Toon de ophaaldagen van je hoofd-Toon, dan kies je je bakken op de hoofd-Toon.
- **Meldingen ophaaldag:** wanneer de bak op het dimscherm staat. Kies **Nooit**, **Altijd** of **Dagen vooraf** (1 tot 7), en vanaf hoe laat. Het venster laat meteen zien wat dat betekent, bijvoorbeeld "Zichtbaar van zaterdag 18:00 tot dinsdag 18:00, voor een ophaaldag op dinsdag".

![Afvalkalender](handleiding/30-inst-afval.png)

![Mijn bakken](handleiding/30-inst-afval-bakken.png)

![Meldingen ophaaldag](handleiding/30-inst-afval-meldingen.png)

### Nieuws

**Instellingen → Nieuwslezer:**
- **Feeds:** de RSS-feeds waar het nieuws vandaan komt (maximaal 12). Met de schakelaar zet je een feed aan of uit zonder hem te verwijderen. Het potlood past het adres aan: de Toon test het nieuwe adres en past het pas toe als de feed werkt (**Behoud oude URL** laat alles zoals het was). De prullenbak verwijdert de feed. Onder de lijst kies je **Feed toevoegen...**: typ het adres, of kies **Kies een bekende feed...** voor een lijst met landelijke en regionale nieuwssites, sport, tech en buitenland. Daar voeg je een feed toe met de knop **Toevoegen** bij de feed; een tik ergens anders op de rij doet niets, zodat scrollen nooit iets toevoegt. **Test** laat zien of de feed werkt. Kies je **Toevoegen** zonder te testen, dan test de Toon het adres eerst zelf. Het nieuws wordt opgehaald zolang minstens één feed aan staat; een schakelaar voor het nieuws zelf is er niet meer. Stond het nieuws op jouw Toon uit, dan staan alle feeds uit; zet er een aan om te beginnen.
- **Snelheid ticker:** hoe snel de koppen over het hoofdscherm lopen, van langzaam tot snel. De ticker staat op het hoofdscherm als je de tegel **Nieuws (ticker)** toevoegt en er een feed aan staat. Met **Open nieuws** (rechtsboven) lees je het nieuws direct.

**Het nieuws lezen:** tik op de ticker of op de nieuwstegel. Je ziet de koppen van één feed, met de naam als titel. De knop ernaast brengt je naar de volgende feed, bijvoorbeeld van NOS Nieuws naar NOS Sport; na de laatste begint het weer bij de eerste. Een tik op een kop opent het artikel; met **Vorige** en **Volgende** blader je verder en de X brengt je terug naar de lijst. **Lees op je telefoon...** toont een QR-code met de link naar het artikel. Scan hem met de camera van je telefoon. Rechtsboven brengt **Instellen...** je naar de instellingen van de nieuwslezer.

![Nieuwslezer](handleiding/30-inst-nieuwslezer.png)

### Familie

**Waar iedereen is:** via **Instellingen → Home Assistant → Trackers**. Daar kies je maximaal drie personen of trackers uit Home Assistant (bijvoorbeeld Life360).

### Animaties

**Instellingen → Weergave → Animaties:**
- **Verjaardagen** (uit de agenda), **Seizoenen en feestdagen** (Sinterklaas, vuurwerk, sneeuw) en **Weeranimaties** komen vanzelf. Met **In dimstand** zie je ze ook op het dimscherm.
- **De knoppen**, zoals Feest, Confetti en Hartjes, starten er meteen een, tot het eind van de dag. **Stop** haalt hem weg.

![Animaties](handleiding/30-inst-animaties.png)

---

## 13. Op afstand: browser, telefoon, tweede Toon en VNC

### In de browser of op je telefoon

Open `http://<ip-van-de-toon>:10081/` op je telefoon, tablet of pc. Je ziet een webpagina met de tegels van je hoofdscherm, in dezelfde indeling als op de Toon. Alles loopt live mee.
- **Bedienen:** de temperatuur, het programma, de ventilatie en het gordijn. De andere tegels, zoals energie, water, lampen en het weer, laten de stand zien.
- **Het tandwiel** opent het **Maandoverzicht**, het **Jaaroverzicht** en de pagina's met instellingen die in een browser makkelijker gaan dan op de Toon, zoals lange links en sleutels: Agenda, Afval, Schakelschema, Zonnepanelen, Homey, Home Assistant, PostNL & DHL, Telegram en Clientmodus. Ook de logbestanden vind je hier. De belangrijkste pagina's staan hieronder uitgelegd.
- **De andere instellingen** staan alleen op de Toon zelf. Wil je het hele scherm van de Toon op je pc zien en bedienen, gebruik dan [VNC](#vnc).

Op een telefoon kun je de pagina **aan je beginscherm toevoegen**.

#### Inloggen

**Instellingen → Systeem → Webtoegang:**
- **het adres** dat je in de browser opent, ook als QR-code voor je telefoon;
- **Inloggen vereist:** elke browser vraagt eerst om de gebruikersnaam en het wachtwoord (`/login`);
- **Kies wachtwoord bij volgende bezoek:** je kiest het wachtwoord in de browser. Zet je dit uit, dan typ je het op de Toon;
- **Wachtwoord resetten:** het wachtwoord wordt leeg. Bij het volgende bezoek kies je een nieuw;
- **Toon-API aan:** voor Domoticz en andere software die de originele Toon uitleest. Zet daar poort 10081 in. Dit is vooral nodig onder ReToon, en werkt zonder login, alleen vanaf je eigen netwerk.

Zet je de schakelaar uit, dan kan iedereen in je thuisnetwerk zonder wachtwoord bij de Toon.

![Webtoegang](handleiding/30-inst-webtoegang.png)

#### Reservekopie (`/api/backup`)

`http://<toon>:10081/api/backup` geeft één bestand (`toon-backup-<datum>.tar.gz`) met alles wat je nodig hebt om een nieuwe Toon met jouw gegevens terug te krijgen: de instellingen, indelingen en geschiedenis van FreeToon, de instellingen van ToonStore-apps, en die van het systeem zelf (onder Eneco de grafiekgeschiedenis van hcb_rrd en Eneco's instellingen; onder ReToon het thermostaatprogramma, de WiFi en de Z-Wave-sleutels). Programma's die opnieuw te downloaden zijn zitten er niet in.

- Alleen bereikbaar vanuit je eigen netwerk. Met **Inloggen vereist** aan: ingelogd in de browser, of met gebruikersnaam en wachtwoord van Webtoegang, zoals een NAS of script dat doet:
  `curl -u <gebruiker>:<wachtwoord> -o toon-backup.tar.gz http://<toon>:10081/api/backup`
  Op een Synology kun je dat elke nacht laten lopen met **Configuratiescherm → Taakplanner → Door gebruiker gedefinieerd script**.
- Het bestand bevat wachtwoorden en sleutels (WiFi, Home Assistant, Z-Wave): bewaar het op je eigen netwerk.
- Terugzetten op een nieuwe Toon (zelfde systeem, na het installeren van FreeToon): `tar xzf toon-backup.tar.gz -C /` als root, en de Toon herstarten.

De losse pagina's vallen onder dezelfde login. Elke pagina heeft onderaan een knop **Terug naar Toon**.

#### `/agenda`: agenda's

- **Agenda aan:** zet de agenda op de Toon aan of uit.
- **iCal-links (.ics), één per regel:** plak hier je agenda-links.
  - **Google Agenda:** Instellingen → je agenda → *Geheim adres in iCal-indeling*.
  - **Outlook.com:** Agenda delen → ICS-link.
  - **Webcal:** een link die met `webcal://` begint (of zonder `https://`) wordt vanzelf goed gezet. Dubbele links worden overgeslagen.
- **Home Assistant-kalender (optioneel):** bijvoorbeeld `calendar.familie`.
- **Melding op de Toon voor een afspraak begint** en **Hoeveel minuten van tevoren** (1 tot 1440).
- **Opslaan:** daarna haalt de Toon de agenda meteen op. De pagina ververst vanzelf tot de afspraken binnen zijn.
- **Status** onderaan, bijvoorbeeld *Geladen: 12 komende afspraken* of *Nog niet geladen*. Werkt een link niet, kijk dan in het logboek (`/logs`).

#### `/homey`: Homey

Voor een **Homey Pro (2023)**.
- **Adres:** het IP-adres, eventueel met poort.
- **API-sleutel:** maak er een in de Homey web-app (my.homey.app) → Instellingen → API-sleutels. Geef de sleutel deze rechten:
  - apparaten bekijken en bedienen;
  - zones bekijken;
  - flows bekijken en starten.

  Is er al een sleutel ingesteld, dan zie je sterretjes. Laat het veld leeg om de sleutel te houden. Verander je het adres, vul dan ook de sleutel opnieuw in.
- **Oudere Homey (Early 2016/2018, zonder API-sleutels):** haal op een pc met de Homey CLI eenmalig de **Homey-id** en de **vernieuwsleutel** op met `tools/homey-login.sh` en plak die in de onderste twee velden. Vul ook het **Adres** in; het veld API-sleutel blijft leeg. FreeToon vernieuwt zijn sessie daarna zelf.
- **Opslaan + verbinden:** de pagina ververst tot de verbinding er is.
- **Status:**
  - *Verbonden: 40 apparaten, 12 flows*.
  - *API-sleutel geweigerd*: verkeerde sleutel of te weinig rechten.
  - *Geen verbinding*: controleer het adres.
  - *Onverwacht antwoord*: is dit wel een Homey Pro?

#### `/solar`: zonnepanelen en de app Omvormers

- **Bovenaan:** de **bron** van de zonnestroom en het vermogen **nu**. Met de app Omvormers ook wat de omvormer meldt: vermogen, opbrengst vandaag en totaal, en hoe lang geleden.
- **Zonder de app:** de pagina zegt dat je eerst **Omvormers** uit de Marktplaats installeert.
- **Met de app:** het instelformulier van de app:
  - **Merk:** kies je omvormer of portal. Er zijn lokale koppelingen en cloud-koppelingen:
    - **lokaal:** Enphase Envoy, Solis/Omnik-wifistick, Fronius, SMA, Kostal, ZeverSolar, SAJ, FP4ALL, openDTU;
    - **cloud of portal:** SolisCloud, SolarEdge, GoodWe, Growatt, Huawei FusionSolar, Hoymiles, PVOutput, SolaxCloud;
    - **Modbus TCP:** SunSpec (onder meer SolarEdge), Huawei SUN2000, Sungrow; Growatt en Solis via een RS485-TCP-gateway;
    - **Domoticz:** een zonne-apparaat in Domoticz.
  - **De velden eronder** hangen af van het merk. Bij elk veld staat uitleg waar je de gegevens vindt.
    - **Lokaal:** het **IP-adres**, soms met een gebruikersnaam en wachtwoord (bij een wifi-stick meestal admin / admin) of een **token** (Enphase met firmware 7 of hoger).
    - **Cloud:** **API-sleutels** (bijvoorbeeld KeyId en KeySecret bij SolisCloud), of je inloggegevens van het portal.
    - **SolarEdge-cloud:** een knop om de Toon bij SolarEdge te **koppelen**. Je logt dan in bij SolarEdge en komt daarna vanzelf terug op deze pagina.
- **Opslaan:** binnen enkele seconden leest de app de omvormer opnieuw uit. De pagina ververst tot de eerste meting er is.
- **Twee installaties:** heb je twee omvormers, bijvoorbeeld een SolarEdge en een GoodWe? Open onderaan **Omvormer 2 (tweede installatie)** en stel de tweede daar in, met hetzelfde formulier. FreeToon telt de opbrengst van beide op (Zon-tegel, dimscherm, statistieken); de tegel van de app toont de som. Kies niet twee keer dezelfde omvormer, en geen HomeWizard kWh-meter die dezelfde panelen meet: dan telt de opbrengst dubbel. Vanaf FreeToon 1.0.26 en Omvormers 0.7.0.

#### `/maand`: maandoverzicht

Eén maand op één A4: wat je huis gebruikte, wat het kostte en wat er opviel. Je opent het met het tandwiel op de webpagina → **Maandoverzicht**, of via `http://<toon>:10081/maand`.
- **Welke maand:** de laatste hele maand. Met de knoppen bovenaan ga je naar een andere maand. De lopende maand telt tot en met gisteren, naast evenveel dagen van de andere maanden.
- **In het kort:** kouder of warmer dan vorig jaar, en of je meer of minder gas en stroom gebruikte. Bij gas is het weer eruit gehaald; is het verschil dan kleiner dan 5%, dan staat er "ongeveer evenveel".
- **De tabel:** gas, stroom, zonnepanelen, teruglevering en water, naast de maand ervoor en dezelfde maand vorig jaar. Je ziet alleen wat je Toon meet.
- **Zonnestroom zelf gebruikt:** wat je panelen maakten, min wat je hebt teruggeleverd, uit de meterstanden. Bovenaan staat welk deel dat is, met vorig jaar ernaast. Heb je een thuisbatterij, dan telt het laden mee als zelf gebruikt. Zonder teruglevering in die maand staat het er niet.
- **Kosten:** met de tarieven die nu op je Toon staan. Heb je een **dynamisch contract** ingesteld, dan telt elke dag met de prijzen van die dag, naar de uren waarin je verbruikte; je ziet dan ook wat je gemiddeld betaalde. De eerste keer kan het ophalen van de prijzen even duren: de pagina ververst dan vanzelf. Vaste kosten en je vergoeding voor teruglevering zitten er niet in.
- **Per dag:** staafjes voor gas en stroom, met de buitentemperatuur.
- **Wat opviel:** de dagen met het meeste en het minste verbruik, je sluipverbruik, het weer en je gasverbruik per graaddag. Is je sluipverbruik duidelijk gestegen (meer dan 10% en minstens 25 W), dan zie je hoeveel, en wat dat ongeveer per jaar kost.
- **Meterstanden:** aan het begin en het eind van de maand.
- **Afdrukken:** de knop rechtsboven. Kies als printer *Opslaan als PDF* om het te bewaren.

Een maand loopt hier net als bij Statistieken van 1 uur in de nacht tot 1 uur in de nacht (in de zomer 2 uur).

**De Toon zegt het als je overzicht klaar is.** Op de 1e van de maand, vanaf 8 uur, staat er een bericht in **Berichten**. Tik erop voor een **QR-code** en scan die met je telefoon: dan opent het maandoverzicht. In januari staat er ook een code voor het jaaroverzicht bij.
- Het bericht komt één keer per maand, en alleen als er van minstens tien dagen metingen zijn. Stond je Toon op de 1e uit, dan komt het later in de eerste week.
- Uitzetten kan bij **Instellingen → Meldingen → Als het maandoverzicht klaar is**.
- Heb je een **tweede Toon als client**, dan zet je het aan of uit op de hoofd-Toon. Het bericht staat op allebei de Toons.

#### `/jaar`: jaaroverzicht

Hetzelfde voor een heel jaar, naast het jaar ervoor. Je opent het met het tandwiel op de webpagina → **Jaaroverzicht**, met de knop **Jaar** boven het maandoverzicht, of via `http://<toon>:10081/jaar`.
- **Welk jaar:** het laatste hele jaar. Met de knoppen bovenaan ga je naar een ander jaar. Het lopende jaar telt tot en met gisteren, naast dezelfde dagen van het jaar ervoor.
- **Per maand:** staafjes voor gas, stroom en zonnestroom, en een tabel met alle maanden. Tik op een maand voor het maandoverzicht.
- **Zonnestroom zelf gebruikt:** per maand en over het hele jaar. Zijn je panelen of je meter er pas sinds de zomer, dan telt alleen die tijd mee; er staat dan een * bij.
- **Dynamisch contract:** de eerste keer haalt de Toon twee jaar aan prijzen op. Dat kan een paar minuten duren; de pagina ververst vanzelf.
- **Afdrukken:** op één of twee A4'tjes.

#### `/schema`: schakelschema

Zet stekkers en lampen op vaste tijden aan of uit. Dit is hetzelfde schema als **Apparaten → Schakelschema** op de Toon.
- **Bovenaan:** de eerstvolgende schakeling (**Volgende:**).
- **Regels:** elke regel heeft **Bewerken**, **Uitzetten / Aanzetten** en **Verwijderen**.
- **+ Nieuwe regel** (of Bewerken):
  - **Apparaat:** alle lampen en stekkers van Home Assistant, Homey, Domoticz, Hue, Z-Wave en HomeWizard. Apparaten die offline zijn, krijgen *(offline)* erachter.
  - **Actie:** Aan of Uit.
  - **Moment:** *Vaste tijd*, *Zonsopkomst* of *Zonsondergang*.
  - **Tijd:** bij een vaste tijd.
  - **Verschuiving in minuten:** bij zon, van −180 tot 180. Bijvoorbeeld 30 minuten na zonsondergang.
  - **Dagen:** ma t/m zo.
  - **Willekeurig ±20 min:** elke dag een ander tijdstip, zodat het lijkt alsof er iemand thuis is.
  - **Actief.**
- **Tweede Toon (clientmodus):** het schema draait op de hoofd-Toon. Stel het daar in.

#### `/telegram`: de Telegram-bot

Dezelfde keuzes als **Instellingen → Telegram** op de Toon: het bot-token, welke meldingen de bot stuurt, chats goedkeuren of weigeren, en een testmelding. Het token wordt nooit teruggestuurd: je ziet alleen het begin en de laatste vier tekens.

#### `/foto`: je eigen foto achter het dimscherm

Kies een foto op je telefoon of computer, schuif hem goed en stuur hem naar de Toon. Zie [Een foto achter het dimscherm](#een-foto-achter-het-dimscherm).

#### `/logs`: logboeken en hulp bij problemen

- **Logbestanden:** `toonui.log` (en de vorige, `toonui.log.1`), `ui_launcher.log`, `x11vnc.log` en de logs van je apps. Elk met **Bekijken** en **Download**.
- **Diagnose (`freetoon-diag.txt`):** een rapport voor support. Het bevat de processen, de OT Bridge, de ketelstatus en de laatste ketelregels, zonder wachtwoorden. Ook bereikbaar als `http://<toon>:10081/diag`, en zelfs onder de Eneco-interface via `http://<toon>/freetoon-diag.txt` (elke minuut ververst).
- **Ketel-log:** legt **60 minuten** vast wat de thermostaat met de ketelmodule uitwisselt.
  - **Starten:** happ_thermstat herstart dan even.
  - **Tijdens het opnemen:** de pagina toont hoe lang het nog loopt.
  - **Download:** na afloop, of ook onder de Eneco-interface via `http://<toon>/freetoon-ketellog.txt`.
  - **Wanneer gebruiken:** handig als de ketel niet doet wat je verwacht en iemand op het forum wil meekijken.
- **Onderaan:** links naar `/homey` en `/solar`.

#### Voor de techneuten

De Toon heeft ook een API (`/api/...`) waarmee je hem vanuit scripts of domotica bedient. Voorbeelden: de huidige toestand opvragen, de temperatuur of het programma zetten, of [grote meldingen](#11-meldingen-en-telegram) sturen (`/api/notify`, zie [NOTIFY.md](NOTIFY.md)).

### Een tweede Toon (clientmodus)

**Instellingen → Systeem → Clientmodus** maakt van een tweede Toon een kopie van de eerste (de master):
- **Weergave:** hij toont de thermostaat, ketel, energie en lampen van de master.
- **Bediening:** gaat naar de master.

Vul het IP van de master in. Heeft de master een login voor Webtoegang, vul dan ook die gebruiker en dat wachtwoord in.

![Clientmodus](handleiding/30-inst-clientmodus.png)

### VNC

Met **Instellingen → Systeem → VNC** zie en bedien je het scherm van de Toon vanaf je pc, tablet of telefoon. Gebruik een VNC-programma met het adres dat in het venster staat (poort 5900). Zet **Vereis wachtwoord** aan als niet iedereen op je netwerk erbij mag.

![VNC](handleiding/30-inst-vnc.png)

---

## 14. Alle instellingen van A tot Z

Het tandwiel rechtsboven opent **Instellingen**. Links staan vijf groepen, rechts de tegels van die groep. Rechtsboven op een tegel zie je of iets aan of uit staat.

![Weergave](handleiding/20-inst-weergave.png)

![Thermostaat & energie](handleiding/20-inst-thermostaat-energie.png)

![Apps](handleiding/20-inst-apps.png)

![Smart home](handleiding/20-inst-smart-home.png)

![Systeem](handleiding/20-inst-systeem.png)

| Tegel | Groep | Wat je er instelt | Zie |
|---|---|---|---|
| **Afval** | Apps | Afvalverwerker, welke bakken je hebt, ophaaldag op het dimscherm | [12](#afval) |
| **Agenda** | Apps | Agenda's via een link of uit Home Assistant, herinneringen | [12](#agenda) |
| **Animaties** | Weergave | Feestelijke effecten | [12](#animaties) |
| **Camera's** | Smart home | Tot vier camera's, met een beeld op de tegel | [8](#cameras) |
| **Clientmodus** | Systeem | Deze Toon als kopie van een andere Toon | [13](#een-tweede-toon-clientmodus) |
| **Domoticz** | Smart home | IP-adres, gebruiker en wachtwoord (een eigen Domoticz-gebruiker beperkt welke apparaten de Toon ziet), **Licht/zonwering** | [schermafdruk](handleiding/30-inst-domoticz.png) |
| **Energie** | Thermostaat & energie | Opent de statistieken | [7](#7-statistieken) |
| **Herstarten** | Systeem | Alleen FreeToon herstarten (ongeveer 10 seconden), of de hele Toon (een paar minuten) | [schermafdruk](handleiding/30-inst-ui-herstarten.png) |
| **Info en updates** | Systeem | Versies, Toon, aan sinds, netwerk, tijd, opslag. Met **Updates** (versie, bijwerken, release-notes), **Logs** (FreeToon, opstarten, systeem) en **Ontwikkelaar** (CPU, geheugen, beeldjes per seconde, aanrakingen op het scherm) | [1](#bijwerken) |
| **Home Assistant** | Smart home | IP-adres, token, apparaten, energie-sensoren, deurbel, trackers, agenda | [8](#8-apparaten-lampen-stekkers-en-zonwering) |
| **Homey** | Smart home | IP-adres en API-sleutel (maak die in de Homey-webapp: Instellingen > API-sleutels) | [schermafdruk](handleiding/30-inst-homey.png) |
| **Ketel** | Thermostaat & energie | Verbinding (keteladapter of OTGW), OpenTherm of Aan/Uit, maximale watertemperatuur, voorverwarmen, temperatuurcorrectie, stap van - en + | [5](#ketel) |
| **Ketel via Toon** | Systeem | De ketel hangt aan een andere Toon | [5](#ketel-via-een-andere-toon) |
| **Marktplaats** | Apps | Apps installeren en bijwerken | [10](#marktplaats) |
| **Meldingen** | Apps | Meldingen van buiten, stille uren, sleutel, bericht bij meer sluipverbruik en als het maandoverzicht klaar is | [11](#11-meldingen-en-telegram) |
| **MQTT** | Smart home | Broker, gebruiker, **Topics ontdekken**. Met een broker ingesteld verschijnt de Toon ook vanzelf in Home Assistant (MQTT-discovery): als thermostaat die je kunt bedienen, met ketel- en luchtsensoren. Waarden die de Toon zelf niet meet (CO2, TVOC, luchtvochtigheid, aanvoer- en retourtemperatuur) kun je via MQTT aanleveren, zie [SENSOR-INPUT.md](SENSOR-INPUT.md). | [schermafdruk](handleiding/30-inst-mqtt.png) |
| **Nieuwslezer** | Apps | Nieuwsticker en RSS-feeds | [12](#nieuws) |
| **Philips Hue** | Smart home | Bridge koppelen, lampen bekijken | [schermafdruk](handleiding/30-inst-philips-hue.png) |
| **Pincode** | Systeem | Een pincode van 4-6 cijfers voor instellingen, voorkeurstemperaturen, + en − en het programma | [schermafdruk](handleiding/30-inst-pincode.png) |
| **Scherm** | Weergave | Kleurthema, taal, dimmen, helderheid, foto achter het dimscherm, scherm uit, verbruiksbalken | [4](#scherm-en-dimmen-instellen-instellingen--weergave--scherm) |
| **Schoonmaken** | Weergave | Het scherm 30 seconden op slot om het schoon te vegen | [schermafdruk](handleiding/30-inst-schoonmaken.png) |
| **Stekkers**, **Ventilatie** | Smart home | HomeWizard-stekkers, Itho en Homey | [9](#9-energie-water-en-zon-koppelen) |
| **Stijl en systeem** | Systeem | Tegel-stijl, Oude Toon-stijl of de originele Toon, keuzescherm bij het opstarten | [1](#terug-naar-de-originele-eneco-interface) |
| **Stroom en gas**, **Zon**, **Water** | Thermostaat & energie | Welke meter de Toon leest en wat er op de tegel staat | [9](#9-energie-water-en-zon-koppelen) |
| **Tegelindeling** | Weergave | Het hoofdscherm, pagina 2 tot en met 5 en het dimscherm: waar de tegels staan, hoe groot ze zijn en wat ze laten zien | [3](#3-de-indeling-aanpassen) |
| **Telegram** | Apps | Bot, chats, meldingen | [11](#telegram-bot) |
| **Temperatuurlog** | Thermostaat & energie | Grafiek van kamer, gewenste temperatuur en buiten (24 uur) | [schermafdruk](handleiding/30-inst-temperatuurlog.png) |
| **Thermostaat** | Thermostaat & energie | Het thermostaatscherm: temperatuur per stand, boost, vakantie | [5](#het-thermostaatscherm) |
| **VNC** | Systeem | Het scherm op je pc zien en bedienen | [13](#vnc) |
| **Webtoegang** | Systeem | Bediening via de browser, login, Toon-API | [13](#in-de-browser-of-op-je-telefoon) |
| **Weekschema** | Thermostaat & energie | De schakelpunten per dag | [5](#programma-weekschema) |
| **Weer** | Apps | Plaats, weer op het dimscherm, radar | [6](#6-weer) |
| **WiFi** | Systeem | Netwerken zoeken en verbinden, WiFi delen met bezoek | [schermafdruk](handleiding/30-inst-wifi.png) |
| **Z-Wave** | Smart home | De ingebouwde Z-Wave: apparaten toevoegen, verwijderen en hernoemen; op het tabblad **Netwerk** een repeater koppelen en de verbinding met de meteradapter testen | [schermafdruk](handleiding/30-inst-z-wave.png) |

---

## 15. Problemen oplossen

| Probleem | Wat te doen |
|---|---|
| Het scherm reageert niet meer | **Instellingen → Herstarten → Scherm herstarten**, of houd de Toon even zonder stroom |
| FreeToon start niet | Start een nieuwe versie drie keer achter elkaar niet goed op, dan zet de Toon zelf de vorige versie terug die wel werkte. Je krijgt daarover een bericht in de inbox, en die nieuwe versie wordt bij **Updates** overgeslagen. Lukt ook dat niet (of is er geen vorige versie), dan schakelt de Toon terug naar de Eneco-interface (op ReToon: naar het ReToon-scherm). Je kunt ook in het keuzescherm bij het opstarten **Start Originele Toon** kiezen. |
| Er staat "--" op een tegel | De bron geeft geen gegevens. Controleer het IP-adres en, bij HomeWizard, of de **Lokale API** aan staat. Zie de log via `http://<toon>:10081/logs`. |
| Een vraag op het forum | Stuur het diagnoserapport mee: `http://<toon>:10081/diag` (er staan geen wachtwoorden in) |
| Problemen met de ketel | Op de pagina `/logs` kun je een **ketel-log** starten. Die legt 60 minuten de communicatie met de ketel vast, zie [/logs](#logs-logboeken-en-hulp-bij-problemen). |
| Je wilt terug naar Eneco | **Instellingen → Systeem → Stijl en systeem**, dan **Kies dit scherm** onder **Originele Toon** |

Vragen, fouten en wensen zijn welkom op het forum of op GitHub: <https://github.com/ToonzDev/freetoon-lvgl>.
