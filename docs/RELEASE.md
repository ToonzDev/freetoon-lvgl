# Making a FreeToon release

The steps for one release, in order. Written down so a release does not depend on
one person's memory. Versions are `1.0.N`; the tag is the
bare number, without a `v`.

## 1. Before you start

- [ ] Everything for the release is on `main` and pushed. CI on that commit is green
      (static checks, simulator soak, layout check, both ARM builds with ABI check,
      web build). A red CI blocks the release.
- [ ] The changes since the last release ran on a real Toon: a Toon 2 (.16) and,
      when Toon 1 code changed, a Toon 1 (.24). On ReToon too when ReToon code changed.
- [ ] No open regression from users on the previous release.
- [ ] Cadence: at most one release a day, unless there is a reason (a fix that users
      wait for).

## 2. Build

Build in WSL on the native file system (`~/ftwork`), not on `/mnt/c`, from exactly the
release commit.

- [ ] `make TARGET=toon2 BUILD_VERSION=1.0.N` and `make TARGET=toon1 BUILD_VERSION=1.0.N`
      in fresh build directories (`build-rel-1.0.N-toon2`, `-toon1`). Pass
      `BUILD_VERSION`, else the binary reports a `git describe` version.
- [ ] No compiler warnings in either log.
- [ ] `make abi-check` for both targets: no imports beyond the baseline.
- [ ] `strings toonui | grep -x 1.0.N` finds the version.
- [ ] `setarch -R make test` (all host tests; `setarch -R` is needed for the TSan test on
      this WSL kernel) and `toonui-sim settingstest`.
- [ ] Web UI: `BUILD_VERSION=1.0.N sh web/build.sh` (Toon 2 `index.html`, `index.js`,
      `index.wasm`).

## 3. Assemble `release_v1.0.N/`

The folder is not committed (`release_*/` is in `.gitignore`).

- [ ] `toonui`, `toonui-toon1`: from this build.
- [ ] `index.html`, `index.js`, `index.wasm`: from `web/build`.
- [ ] Helpers: rebuild only the ones whose source changed since the last release,
      otherwise copy them unchanged from `release_v1.0.(N-1)/` (identical hashes let the
      installer skip them):
      `wastefetch(-toon1)`, `freetoon_zwave(-toon1)`, `p1bridge(-toon1)`,
      `quby_bridge(-toon1)` (needs the old Toon 1 toolchain), `libttysniff.so`
      (`ttysniff/build.sh`), `fbvnc_input`, `x11vnc(-toon1)`.
- [ ] `SHA256SUMS`: made in WSL (`sha256sum -b`, the `*` format), one line per asset.
      `sha256sum -c SHA256SUMS` passes.
- [ ] `RELEASE_NOTES_1.0.N.md`: what users notice, in plain English with the Dutch names
      of screens and settings as the Toon shows them ("Instellingen > Verwarming"); a
      release that follows others on the same day includes their notes. Name the
      contributors and the forum reports it fixes.

## 4. Check on the Toons

- [ ] Copy `toonui` to .16 and `toonui-toon1` to .24 and run the dynamic linker's check
      (`/lib/ld-linux*.so.3 --verify <file>`): rc 0 on both. Same for a rebuilt helper.
- [ ] If install.sh or a script changed: an update through the Update screen on a test
      Toon before the release goes out (install.sh is taken from the release tag).

## 5. Publish

- [ ] Tag `1.0.N` on the release commit and push it (GitHub Desktop or git).
- [ ] Create the GitHub release from that tag: title `1.0.N`, the release notes, all
      assets including `SHA256SUMS`. Not a pre-release, unless it is a beta (see 6).
- [ ] Check through the API that the release is "latest" and has every asset.
- [ ] Marketplace apps that need this version: set their `min_toonui` in
      freetoon-integrations' catalog and push that after the release is out.
- [ ] Install it on one Toon through the Update screen; check the version and the log.
- [ ] A short note on the forum topic.

## 6. Beta and stable

Today releases go straight to stable after the checks above. The proposed rule,
for larger or risky changes: publish as a pre-release (the beta channel
offers it), give it a few days on the maintainer's Toons and with beta users, then
publish the same build as the next stable release. A withdrawn release keeps its tag:
a new build must get a new version number, never re-use one that may have been
downloaded.

## 7. If a release breaks something

- Withdraw it on GitHub (Toons then see the previous release as the newest).
- Fix on `main`, and release the next version number with the fix.
- A Toon that fails to start FreeToon three times falls back to the original
  software by itself; a user can also pick it in the boot picker.
