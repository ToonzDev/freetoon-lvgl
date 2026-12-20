# Pull request voor ToonSoftwareCollective/wastecollection_plugins

Titel: Add provider 57: Afvalapp Utrecht (mijnafvalwijzer.nl stops for Utrecht)

## Bestanden

* `wastecollectionProvider_57.js` (nieuw): kopie van `plugins/wastecollectionProvider_57.js` in freetoon-lvgl.
* `plugin_index.json`: voeg deze regel toe achter provider 56 (let op de komma):

```json
{"friendlyName":"Afvalapp Utrecht (utrecht.nl)", "provider":"57", "data": ["zipcode","housenr"], "info":"Plugin voor de Utrechtse Afvalapp (gemeente Utrecht, ook Vleuten, Leidsche Rijn en De Meern). Vervangt mijnafvalwijzer.nl voor Utrecht, dat stopt. Vul postcode en huisnummer in, met toevoeging, bijvoorbeeld 118A. Onofficieel: niet van de gemeente Utrecht."}
```

* `wastecollectionProvider_1.js` (optioneel, zelfde wijziging als in freetoon-lvgl `plugins/`): voor een Utrechts adres wordt eerst de Afvalapp gebruikt. Zo hoeven bestaande gebruikers niets om te zetten.

## Tekst

mijnafvalwijzer.nl toont voor Utrecht sinds 12-10-2026 de melding "Afvalwijzer stopt" en verwijst naar de Utrechtse Afvalapp. Deze provider leest dezelfde bron als de app (Burgerportaal), net als het HA-project martijnvwezel/afvalapp-utrecht-ha (MIT).

Stappen: anoniem aanmelden bij Google (publieke web key van de app), adres opzoeken op postcode en huisnummer, kalender ophalen. Per ronde 3 aanvragen, of 2 als de host een key/value-opslag heeft (`__kv_get`, `__kv_set`) en het adres al kent.

Vereist een host die:
* `XMLHttpRequest.setRequestHeader` doorgeeft (nodig voor `authorization`), en
* een HTTP-status van 400 of hoger als `status` teruggeeft.

freetoon-lvgl `wastefetch` doet dit sinds de wijziging in de branch `waste-utrecht`. De oude Toon-app ondersteunt het niet: daar geeft de provider geen data.

Getest met `wastefetch` op de Mac: 3454HK 118A (het testadres van het HA-project; ook "118 A") en een paar andere adressen in de stad. De API geeft per adres GFT, PK, KERST en soms RST (restafval in de binnenstad). Een adres kan zonder schema zijn (HTTP 204) terwijl de eenheden in hetzelfde gebouw (122A, 122B) er wel een hebben: het script probeert dan de andere toevoegingen.

Onofficieel: niet gemaakt of ondersteund door de gemeente Utrecht. De web key en de organisatie-id kunnen veranderen.
