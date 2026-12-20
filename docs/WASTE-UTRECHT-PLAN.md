# Afvalkalender Utrecht: plan

Stand 20 dec 2026. Branch `waste-utrecht` (van origin/main c20d2c4).

## Gekozen aanpak (20 dec, avond)

Mijnafvalwijzer geeft voor Utrecht na de jaarwisseling niets meer terug. Daarom is **provider 1 zelf aangepast** en komt er geen aparte provider 57:

* `plugins/wastecollectionProvider_1.js`: bij een postcode van 3400 tot 3599 probeert hij eerst de Utrecht-API (Afvalapp). Staat het adres daar niet, of faalt de API, dan gaat hij verder met mijnafvalwijzer zoals voorheen.
* `wastefetch.c`: `setRequestHeader` geeft koppen nu door aan curl (elke kop gecontroleerd en gequoot), en een 4xx/5xx komt als status bij het script aan. Alles onder 400 blijft 200, zoals voorheen.
* `WASTEFETCH_PLUGIN_DIR=<map>`: laadt een script uit die map en downloadt niets. Alleen voor ontwikkeling.

Getest op de Mac met de native `wastefetch`: 3454HK 118A, 118 en "118 A" geven 71 ophaaldagen (Groente/Fruit/Tuinafval, Papier/karton, Kerstboom). 3511AB 1 (geen Utrechts adres) valt terug op mijnafvalwijzer.
Terugvallen op mijnafvalwijzer gebeurt alleen voor een adres dat de Utrecht-API niet kent (de range 3400-3599 bevat ook Nieuwegein, IJsselstein enz.). Een Utrechts adres dat niet laadt houdt de oude data. Het `addressId` wordt bewaard in `/mnt/data/waste_plugins/kv/` (`__kv_get` en `__kv_set` in wastefetch); het toegangsbewijs niet, want het is 1 uur geldig en er zit meer dan een uur tussen twee rondes.
Nog niet getest: Toon 1, en providers met POST (Ximmio) met de nieuwe binary.
Het script moet nog naar ToonSoftwareCollective (pull request) of naar een eigen bron.

Hieronder het oorspronkelijke plan.

## Probleem

mijnafvalwijzer.nl stopt voor Utrecht eind 2026. Provider 1 leest de HTML van die site. Daarna geeft hij voor Utrecht niets meer.
De gemeente heeft een eigen Afvalapp. Die praat met Burgerportaal. Het HA-project
`martijnvwezel/afvalapp-utrecht-ha` (MIT) gebruikt dezelfde bron.

## Wat de API doet (zelf getest, ook op de echte Toon 1)

1. `POST https://www.googleapis.com/identitytoolkit/v3/relyingparty/signupNewUser?key=<publieke web key>` met `{"returnSecureToken":true}`. Geeft een anoniem `idToken` (1 uur geldig). Geen account nodig.
2. `GET https://europe-west3-burgerportaal-production.cloudfunctions.net/exposed/organisations/452048812597339479/address?zipcode=3454HK&housenumber=118` met header `authorization: <idToken>`. Geeft een lijst met `addressId` en `addition`.
3. `GET .../organisations/452048812597339479/address/<addressId>/calendar`, zelfde header. Geeft per ophaaldag `collectionDate` (ISO) en `fraction` (GFT, PK, REST, PMD, TEXTIEL, KERST, GROF ...). Test: 71 regels, 26 KB, ruim 4 weken vooruit.
4. Zonder `User-Agent` krijg je 403. Freetoon stuurt al `-A 'Mozilla/5.0'`.

Op de Toon 1 (curl 7.50, OpenSSL 1.0.2h) werken stap 1 tot 3. TLS is geen probleem. Duur: stap 1 2,6 s, stap 2 3,6 s, daarna stap 3 ongeveer even lang. Totaal rond de 10 s op de achtergrond. Dat is goed genoeg voor een ophaalmoment per paar uur.

## Wat er al klopt in freetoon

* Providers zijn JS-scripts uit `ToonSoftwareCollective/wastecollection_plugins`. `wastefetch` (QuickJS) draait ze en maakt een ICS. De UI leest de lijst uit `plugin_index.json`. Een nieuwe provider is dus vooral een nieuw script plus een regel in de index.
* Het scherm Afval vraagt voor "zipcode, housenr" al postcode en huisnummer.
* Het cachebestand `/mnt/data/wastedates.ics` laat de oude data zien als het ophalen faalt.

## Wat niet klopt (te doen)

| # | Wat | Waar | Waarom |
|---|-----|------|--------|
| 1 | Koppen doorgeven | `wastefetch.c` | `setRequestHeader` doet nu niets en `__http_get` krijgt geen koppen mee. Stap 2 en 3 hebben `authorization` nodig. Nieuw: shim bewaart koppen, `__http_get(url, body, koppen)`, curl krijgt `-H '...'` per kop, elk shell-gequoot via `sh_quote`. Eén kop-regel mag geen `\r` of `\n` bevatten. |
| 2 | HTTP-status lezen | `wastefetch.c` | De shim zet status altijd op 200 als er tekst terugkomt. Een 403 of 401 lijkt dan goed. Voeg `-w` met statuscode toe of `-f`, zodat het script een fout ziet. |
| 3 | Nieuw script `wastecollectionProvider_57.js` | plugins-repo (of lokaal, zie keuze) | Stap 1 tot 3, daarna codes omzetten naar de Toon-codes: GFT 3, PK 2, REST 0, PMD 1, TEXTIEL 5, KCA 7, GROF 8, KERST `#`. Onbekend: `?`. Dan `sortArray2` en `writeWasteDates` zoals de andere scripts. |
| 4 | Toevoeging bij huisnummer | script 57 | Er is geen apart veld. Gebruiker typt `118A`. Het script splitst in 118 en `A`. Meerdere treffers en geen toevoeging: kies de regel zonder toevoeging, anders de eerste en log het. |
| 5 | Index-regel | `plugin_index.json` | `{"friendlyName":"Afvalapp Utrecht (utrecht.nl)","provider":"57","data":["zipcode","housenr"],"info":"..."}`. Info vertelt: Utrecht, Vleuten, Leidsche Rijn, De Meern; typ het huisnummer met toevoeging, bijvoorbeeld 118A. |
| 6 | Oude gebruikers | tekst | Bij provider 1 in de info zetten dat Utrecht naar provider 57 gaat. Geen automatische omzetting: de Toon weet de stad niet. |
| 7 | Tests | `lvgl_ui_recovered/tests` | Een fixture met een echt (geanonimiseerd) antwoord, plus een test voor de codeomzetting, het splitsen van `118A` en het quoten van koppen. Handmatig op de Toon: wastefetch 57 3454HK 118A. |
| 8 | Binary uitrollen | `install.sh` | Oude `wastefetch` kan geen koppen. Een Toon met een oude binary geeft bij provider 57 een fout. De nieuwe binary moet mee in de release, en de infotekst van 57 noemt de minimale versie. |

## Keuzes die nog open zijn

* **Waar komt script 57?**
  A. Pull request in `ToonSoftwareCollective/wastecollection_plugins`. Dan gebruikt ook de oude Toon-app het (die kan het niet, koppen ontbreken) en wij hangen af van een merge.
  B. Eigen kopie in freetoon (`PLUGIN_BASE` krijgt een tweede bron, of een map `plugins/` in deze repo). Sneller en onder eigen beheer, maar de index heeft dan twee bronnen.
  Aanbeveling: B voor snelheid, A erachteraan. Eind 2026 is dichtbij.
* **Vervaldatum van het token**: elke ophaalronde maakt een nieuwe anonieme gebruiker. Dat is goed genoeg (een paar keer per dag). Geen token bewaren.
* **Horizon**: de API geeft ruim 4 weken. De dim-pagina en de tegel hebben genoeg, maar de lijst in Afval toont minder dan bij andere providers. Alleen een melding in de info.
* **Risico**: de web key en de organisatie-id zijn van een community-project, niet van de gemeente. De gemeente kan ze wijzigen. Daarom: foutmelding in het scherm ("Utrecht reageert niet") en het opgeslagen antwoord blijft staan.

## Volgorde

1. Fixture en test schrijven (stap 7).
2. `wastefetch` aanpassen (1 en 2).
3. Script 57 schrijven en lokaal draaien met `wastefetch 57 3454HK 118A`.
4. Toon 1 binary met `docker-build-toon1-rosetta.sh`, op de echte Toon proberen.
5. Index-regel en README/handleiding (5, 6, 8).
6. PR met schermafbeelding van het Afval-scherm.
