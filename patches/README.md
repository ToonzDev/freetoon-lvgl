# Patches to the vendored LVGL submodule

`lvgl_ui_recovered/src/lvgl` tracks **upstream** `lvgl/lvgl`, so local fixes
cannot be committed into it — and a fresh `git clone --recursive` would silently
come up without them. Every patch freetoon needs against LVGL therefore lives
here, and the build applies them automatically.

`make` (any target) depends on the `lvgl-patches` target, which applies each
`patches/lvgl-*.patch` to the submodule if it isn't applied already. It is
idempotent — re-running does nothing — and it fails the build loudly rather than
compiling an unpatched tree.

To apply them by hand:

    make -C lvgl_ui_recovered/src lvgl-patches

## The patches

- **`lvgl-0001-gifdec-accept-gif-without-global-color-table.patch`**
  LVGL's GIF decoder rejects any GIF with no Global Color Table. Buienradar's
  radar animation is exactly that — no GCT, every frame carrying its own Local
  Color Table — so without this the radar image on the weather screen fails to
  decode and never renders. The patch accepts the no-GCT case, leaves the GCT
  empty, and (importantly) skips the GCT byte read so it doesn't consume bytes
  belonging to the first frame block.

- **`lvgl-0002-font-euro-and-superscript3-glyphs.patch`**
  Adds the Euro sign (€) and superscript 3 (³, for m³) to the built-in
  Montserrat fonts. Without it every price and gas volume shows a missing
  glyph.

- **`lvgl-0003-draw-sw-transform-alpha8-with-recolor.patch`**
  The software renderer could not rotate or scale `LV_IMG_CF_ALPHA_8BIT`
  images with recolor; the animation overlay (leaves, hearts) depends on it.

- **`lvgl-0004-align-to-set-align-style-only-on-change.patch`**
  `lv_obj_align_to` set the align style on every call, and setting a style
  redraws the object even when the value is the same. FreeToon re-aligns
  labels on every UI refresh, so labels that did not move were redrawn all
  the time. With the patch the style is only set when it changes
  (`lv_obj_set_pos` already compared). Idle redraw on the dim screens went
  from 0.33-0.37 to 0.22-0.24 screens/s, the home screen to 0.00 (2026-12-05);
  renders are pixel-identical.

- **`lvgl-0005-font-euro-and-superscript3-in-montserrat-16.patch`**
  The same € and ³ glyphs as 0002, for `lv_font_montserrat_16`. That font was
  turned on later (Toon 1 font step, 4bd30fa) and missed 0002, so on Toon 1 a
  € in a 16 px label (for example "gemiddeld € 0,19/kWh" on the prices
  screen) showed as an empty box. Only the two glyphs are added: every other
  glyph (bitmap, metrics, kerning class) is the stock one, byte for byte, so
  nothing else on screen moves. Made in two steps:
  1. `lv_font_conv` 1.5.3 with the exact options of 0002 (only `--size 16` and
     the font name differ), run from `lvgl/scripts/built_in_font`. That converts
     the whole font again, and its rasteriser draws many glyphs a pixel
     differently from the stock file (1 to 31 pixels changed on 21 Toon 1 screens).
  2. `scripts/font_add_glyphs.py <stock.c> <converted.c> <out.c>` takes the stock
     file and copies in only the glyphs that are new in the converted one; it
     checks that all stock glyphs are unchanged before it writes.
  Turning on another built-in Montserrat size needs the same treatment.

- **`lvgl-0006-font-e-diaeresis-in-montserrat.patch`**
  The letter ë (U+00EB, "Bestand kopiëren" on the Afval chooser) in `lv_font_montserrat_12`, `_14`, `_16`, `_18`, `_20`,
  `_22` and `_24`: the sizes of text (28 and up are the big numbers). Made like 0005: `lv_font_conv` 1.5.3 with the options in
  the font's header and `-r ...,0x20AC,0xEB`, then `scripts/font_add_glyphs.py` so that every stock glyph stays byte for byte
  the same; the script prints "all 159 stock glyphs unchanged" for each size. Another letter that the Dutch UI needs (é, ï)
  is the same recipe with one more code point; add it to `scripts/check_font_chars.py` too.

- **`lvgl-0007-font-e-acute-in-montserrat.patch`**
  The letter é (U+00E9, a Telegram chat name such as "Jan (privé)") in the same seven sizes as 0006, made the same way
  (`lv_font_conv` 1.5.3 with `-r ...,0xEB,0xE9`, then `scripts/font_add_glyphs.py`: "all 160 stock glyphs unchanged" for each size).

- **`lvgl-0008-font-western-accents-in-montserrat.patch`**
  All Western accents in the same seven sizes: the Latin-1 letters U+00C0 to U+00FF (without the signs U+00D7 and U+00F7), oe (U+0152, U+0153), S and Z with caron (U+0160, U+0161, U+017D, U+017E) and Y with diaeresis (U+0178). Names from Telegram, Home Assistant, the agenda and the weather can have any of them. Made like 0006 and 0007, with `-r ...,0xEB,0xE9,0xC0-0xD6,0xD8-0xE8,0xEA,0xEC-0xF6,0xF8-0xFF,0x152,0x153,0x160,0x161,0x178,0x17D,0x17E`. So many neighbouring letters make `lv_font_conv` split the character map in more ranges: `scripts/font_add_glyphs.py` now takes the whole character mapping (the lists and the cmap table) from the converted file, and still checks that every stock glyph is byte for byte the same ("all 161 stock glyphs unchanged" for each size).

0002 and 0003 were first committed inside the submodule itself (2026-11),
which made the superproject point at a commit that exists only on one PC: a
fresh clone could not build. Never commit inside the submodule; add a patch
here instead.

## Patches on top of patches

The Makefile applies the patches in name order, and a patch counts as applied when it reverses cleanly. When a
patch is made on top of an earlier one (0006 adds a glyph to fonts that 0002 and 0005 changed), the earlier one no
longer reverses cleanly; the Makefile then accepts it as applied when a later patch reverses cleanly. Make such a
patch from the tree with the earlier patches applied, and number it after them.

## Adding a patch

    cd lvgl_ui_recovered/src/lvgl
    # ...edit...
    git diff src/path/to/file.c > ../../../patches/lvgl-000N-what-it-does.patch

Keep the `git diff` format (paths relative to the submodule root) — that's what
`git -C lvgl apply` expects.

The submodule is marked `ignore = dirty` in `.gitmodules`, so the applied
patches do not show up as uncommitted changes. Do not commit inside the
submodule; that is what made fresh clones unbuildable.
