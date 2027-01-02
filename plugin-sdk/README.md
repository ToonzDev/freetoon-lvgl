# Your own tile in FreeToon

An app from the Marktplaats can draw its own tile on the home screen: a clock, a scene with a house and the weather,
anything LVGL can draw, in every size up to a whole page (12 x 8). It is a small library (`.so`) next to the app's
`manifest.json`. FreeToon loads it, tells it what changed, and lets it move while it is on the screen. An update of
FreeToon leaves your tile alone.

This needs FreeToon 1.0.55 or newer. An older one shows the normal tile of the app. The same library can bring a block for
the dim screen: that needs 1.0.56, and 1.0.55 ignores it.

## Try the example

You need Linux (or WSL), `make` and `gcc`; for the Toons also the two compilers of `scripts/setup-toolchains.sh`.

    git clone --recursive https://github.com/ToonzDev/freetoon-lvgl
    cd freetoon-lvgl/plugin-sdk
    make                          # example-weather, for both Toons and for the simulator
    make check                    # do the two for the Toons load on a Toon?

The result is the folder `example-weather/out/voorbeeldweer/`:

| File | For |
|---|---|
| `voorbeeldweer_tile.toon2.so` | Toon 2 (1024 x 600, 32 bits colour) |
| `voorbeeldweer_tile.toon1.so` | Toon 1 (800 x 480, 16 bits colour) |
| `voorbeeldweer_tile.sim.so`, `.sim1.so` | the simulator, at the size of a Toon 2 and of a Toon 1 |

**On your Toon:** copy the folder to `/mnt/data/integrations/` (for a Toon 2 you can leave out the other three
libraries), restart FreeToon, and add the tile: Settings, Tegelindeling, + Tegel, tab Apps.
For the next version, never write over a library that is in use: that crashes FreeToon. Delete the old one first, or copy
yours under another name and `mv` it in its place. Then restart FreeToon.

**On your PC**, without a Toon: build the simulator (`make TARGET=sim` in `lvgl_ui_recovered/src`) and give it your
folder. `sh scripts/app_tile_test.sh lvgl_ui_recovered/build-sim/toonui-sim /tmp/pictures` shows how: it runs the
example with made-up weather and saves pictures of it.

## Make your own

Copy `example-weather/` to a folder of your own, give it another `id` in `manifest.json` (letters, digits, `-`, `_`) and
the same `id` in the `.c` file, and build it with `make APP=my-folder`. Everything your tile can use is in one file with
comments: `lvgl_ui_recovered/src/ft_tile_api.h`.

| FreeToon calls | When |
|---|---|
| `create` | the tile is put on the screen: make your objects in `ctx->parent` |
| `update` | something changed: the weather, the thermostat, energy, waste, or a new minute |
| `tick` | up to 20 times a second, only while the tile is on the screen |
| `show` | the tile came on the screen, or went |
| `tap` | the user taps it. Leave it out: a tap opens the app's own screen, when it has one |
| `destroy` | the tile goes: free your memory (FreeToon deletes the objects) |

After a change of the size, the theme or the language the tile is made again, so you never have to resize anything.
What `ctx->host` can give you: the weather, the thermostat, energy, the next waste collection, FreeToon's fonts and the
colours of the theme, the user's language, opening one of FreeToon's screens, and a place for your own settings.

## A block for the dim screen

Next to `FT_TILE_PLUGIN`, or instead of it, the library can have `FT_DIM_PLUGIN`: the same fields, its own functions. The user
adds it with Settings, Tegelindeling, Dimscherm, + Tegel. The example has one: the house at night.

- The dim screen is on day and night: `tick` comes at most 5 times a second, and a block gets a tenth of the processor.
- No background of your own: behind your block is black, a tile of the theme, or the user's photo. Use light colours, no
  large light areas. `ctx->host->color()` and `light_mode()` answer for the dim screen.
- A tap wakes the Toon. It never reaches your block, so leave out `tap`.
- The size is in the same cells of 12 x 8, at least 2 x 2.

## The rules

1. **Never wait.** No network, no `sleep`, no big files: FreeToon stands still while your code runs. An app that fetches
   something does that in its own program (`binary` in the manifest), as the other apps do.
2. **No `lv_timer` and no `lv_anim` of your own.** Move things in `tick`. That stops by itself when nobody can see it.
3. **Stay inside `ctx->parent`**, and keep the top right corner free of things to tap: `ctx->corner_w` by `ctx->corner_h`
   pixels of it can be under the settings button. On page 1 there can be more buttons at the left of it. On a whole page
   the dots of the pages are at the bottom right.
4. **Expect that something is not known.** Numbers are then `NAN`, texts are empty. Test that too.
5. **Keep it small.** A Toon 1 has one slow processor and little memory:
   - let small objects move, not big ones: LVGL draws again what lies under them;
   - at most about 15 moving objects: with more than 32 changed bits LVGL draws the whole screen again;
   - put pictures in the library in the colours of the screen (`LV_IMG_CF_TRUE_COLOR`), not as PNG;
   - your tile gets a fifth of the processor: when a step and its drawing together take longer than 10 ms, FreeToon calls
     `tick` less often. From 20 ms on that is in the log (`[apptile]`). Use the `ms` that `tick` gets: then your movement
     keeps its speed. The example as a whole page with rain and smoke gets 10 to 20 steps a second on a Toon 2 (21 % of
     the processor) and 7 to 9 on a Toon 1 (26 %);
   - a colour that changes from one to another shows stripes on a Toon 1, which has 16 bits colour.

## When it goes wrong

Your tile runs inside FreeToon, so when it crashes, FreeToon crashes. At its next start FreeToon switches your tile off,
says so on the tile and puts a message in the inbox. A tap on the tile tries it again; an update of the app does too.

Not caught:

- a tile that never comes back from a call (the screen then stands still, also after a restart);
- a function that calls itself without end. When that happens at every start, FreeToon goes back to its previous version;
- a crash in LVGL that comes from an event of your own, such as `LV_EVENT_CLICKED` on a button. A crash in your own code is
  caught there too.

Then remove the app over SSH, `rm -r /mnt/data/integrations/<id>`, and restart FreeToon.

The log says why a tile is not there: `grep apptile /var/volatile/tmp/toonui.log`.

| On the tile | What to do |
|---|---|
| Werk deze app bij in de Marktplaats | the library was made with another LVGL or `lv_conf.h`: build it again with this FreeToon's source |
| heeft een nieuwere FreeToon nodig | it was made for a newer `ft_tile_api.h` |
| kan niet worden geladen | see the log: often a function that FreeToon or the Toon does not have |
| Maak deze tegel groter | the tile is smaller than your `min_w` x `min_h` |

## Share it in the Marktplaats

    make package APP=my-folder        # my-folder/out/<id>.tgz, for both Toons

Then a pull request in [freetoon-integrations](https://github.com/ToonzDev/freetoon-integrations): your source in
`integrations/<id>/`, the package in `packages/`, and an entry in the catalog with `"own_tile"` and `"min_toonui"`. Its README
says how.

Check first:

- [ ] `make check` says ok for both Toons.
- [ ] Looked at in the smallest size you allow and as a whole page, in the dark and the light theme.
- [ ] Looked at without data (no weather, no waste calendar).
- [ ] An hour on a real Toon, if you can a Toon 1: the log has no `[apptile]` lines but `loaded`.
