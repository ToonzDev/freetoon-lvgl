# Signing FreeToon releases (plan)

Status: PARKED by the maintainer (2026-12-23): not needed right now. Written down so it can be picked up
later. Review step 4 ("signing").

## Why

A Toon updates itself: the auto-update and the Update screen download the newest release from GitHub and
install it as root. Today the Toon trusts whatever GitHub hands out. Anyone who can change a release (a
stolen GitHub login or token, a compromised CI or contributor account, a hijacked download) can put their
own program on every FreeToon Toon at the next update.

A signature closes that: the maintainer signs each release with a private key that never leaves their own
PC, and the Toon only installs what carries a valid signature for the public key built into FreeToon.

What it does not protect against: a stolen private key, and the very first install (there is nothing on the
Toon yet to check with).

## What we have today (checked 2026-12-23)

- `SHA256SUMS` is in every release since 1.0.36, but **install.sh does not check downloads against it**: it is
  only used to skip files that did not change. A downloaded toonui is only checked to be an ELF file.
- **install.sh and the scripts it installs** (ui_launcher.sh, inittab_edit.sh, integrations-install.sh,
  99-freetoon.sh, ...) are fetched from the repository (`raw.githubusercontent.com/<repo>/<tag>/...`), not
  from the release, and are in no list of hashes. When the tag's install.sh cannot be fetched, the update
  falls back to **main's** install.sh (update_check.c), which can be another version than the release.
- toonui already contains monocypher 4.0.2 (used for the e-fan lamp), which has EdDSA signing and checking
  (`crypto_eddsa_sign` / `crypto_eddsa_check`, Ed25519 with BLAKE2b). No new library is needed.

So signing comes in two parts: first make the hashes mean something (every file checked), then sign the
list of hashes.

## The design

### 1. One list that covers everything

- Every file the update installs becomes a **release asset**: the binaries and web files as now, plus
  install.sh and every script it installs. Nothing is fetched from the repository any more during an
  update, and there is no fallback to main.
- `SHA256SUMS` lists all of them (as now, made in WSL with `sha256sum -b`).

### 2. A signature on that list

- One key pair, made once on the maintainer's PC with a small tool in the repository:
  `tools/ftsign keygen` (monocypher, built for WSL). It writes the secret key (keep offline, with a
  backup) and prints the public key (32 bytes, goes into the code).
- Per release: `tools/ftsign sign release_v1.0.N/SHA256SUMS` writes `SHA256SUMS.sig`, which is uploaded as
  one more asset. One extra command in the release recipe.
- The public key is compiled into toonui. toonui accepts a short list of keys (now one), so a second
  maintainer key or a planned key change can be added in a release beforehand.

### 3. Who checks what

- **The update on the Toon** (Update screen, auto-update): toonui downloads `SHA256SUMS`,
  `SHA256SUMS.sig` and `install.sh` from the release, checks the signature with its built-in key, checks
  install.sh's hash in the list, and only then runs install.sh. It passes the checked list on.
- **install.sh** checks every file it downloads against that list before it places it, and stops on the
  first mismatch (files not yet replaced keep their old version, as with a failed download today).
- **A manual install** (install.sh started by hand, or from the Freetoon app in the ToonStore): when a
  FreeToon is already installed, install.sh asks it to check the signature
  (`/mnt/data/toonui --verify-release SHA256SUMS SHA256SUMS.sig`). The very first install has nothing to
  check with: it relies on GitHub and HTTPS, as today (documented).

### 4. The transition

- **1.0.45: check when present.** A release with a signature must verify, or nothing is installed. A
  release without one still installs, with a line in the log. install.sh checks every download against
  `SHA256SUMS` from now on. 1.0.45 is signed itself.
- **Two releases later: required.** The update refuses an unsigned release. A manual install can still
  install one with an explicit option (for test builds).
- Older Toons (1.0.44 and earlier) do not check. They become protected from the update that brings them
  1.0.45 on; that update itself is still installed the old way.

### 5. Losing or leaking the key

- **Lost** (PC broken, no backup): Toons can no longer be updated automatically once signatures are
  required; users would have to reinstall by hand. So: a backup of the secret key in a second place
  (password manager, or an encrypted USB stick), checked once.
- **Leaked**: the next release adds a new key and removes the old one; Toons that take that release only
  trust the new key from then on. Until they update, the leaked key could sign a false release. That is
  the reason to keep it off GitHub, CI and shared machines.

## Decisions for the maintainer

1. **Where the secret key lives**: on your own PC only (recommended), plus a backup where? (password
   manager or an encrypted USB stick)
2. **One key or more**: only yours, or also one for a second maintainer (for example Hein-Jan) so a release
   can go out when you are away? Each key is a line in toonui.
3. **How long "check when present" lasts** before signatures are required: two releases (proposed), or a
   fixed date.
4. **Marketplace apps** (freetoon-integrations): sign them the same way later, or leave them for now
   (proposed: later; they do not run as root in the update path).

## Work and tests

About a day: the ftsign tool, the check in toonui (download, verify, pass on), install.sh checking every
download, the scripts as release assets, the release recipe (docs/RELEASE.md), and tests: a host test for
signing and checking (good, changed list, changed file, wrong key, missing signature in both transition
phases), an install.sh test against a local fake release, and one real update on .16 and .24 from a signed
test release.
