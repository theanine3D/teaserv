# Caelum modpacks

## Server setup with Teaserv Admin

Place the ZIPs this server requires in `system/caelum-modpacks/`. Fresh native builds and release archives
include this folder, even when empty. In Admin, open **Settings → Caelum modpacks**, press **Refresh** if the
folder changed, and enter a download URL for each ZIP. Names and SHA-256 hashes are filled from the local
ZIPs automatically, for both plain and encrypted Caelum packs. Press **Save**, and upload identical ZIPs
to those URLs. Rebuilt ZIPs with the same filenames keep their URLs when refreshed or after reopening Admin.
Filename associations are kept in `system/caelum-modpacks-admin.json`; the server still reads the standard
`system/caelum-modpacks.txt` manifest. Encrypted packs still need their separately configured server keys.
Invalid ZIPs block saving until fixed; duplicate copies must be removed from the folder.
Restart the server after changing packs that add or modify cards.

### Built-in download server

Servers without another web host can let Teaserv send the ZIPs itself. Turn on **Serve the modpacks from this
server** at the top of **Settings → Caelum modpacks** (off by default), choose the **Download server port**
(default 80; use another, such as 8080, if a program already uses 80) and, if needed, the **Address players
download from** (a host name or IPv4 address; empty uses **External address** under Network, which must then be
an IPv4 address). While it is on, Admin makes every download address itself, as
`http://<address>[:<port>]/modpacks/<file name>`, shows the address fields greyed out with a note, and writes them
into `system/caelum-modpacks.txt` on **Save**. Addresses typed earlier are kept and come back when the download
server is turned off. Restart the server after turning it on or changing the port. Players on the Internet need
the port forwarded on your router; players on your own network may need the local address instead, depending on
your router. `config.example.json` sets the External address to `127.0.0.1`, which reaches only Caelum on the
server's own PC; the page says so, and warns in red when the address is a private network address that is not one
of this PC's (for example `10.0.1.5`), because players could not reach it.

The server reads `TeaservModpackHTTPEnabled` (default `false`) and `TeaservModpackHTTPPort` (default 80) from
`config.json` once at startup (`TeaservModpackHTTPAddress` is used only by Admin). It listens on all IPv4
interfaces and serves only the `.zip` files directly inside `system/caelum-modpacks` (or `CAELUM_MODPACK_DIR`):
`GET` and `HEAD` of `/modpacks/<percent-encoded file name>`, one request per connection, with `Content-Length`;
folders, other file types, names starting with a dot and anything else get 404. At most 32 downloads run at once;
a request must arrive within 20 seconds and a stalled download is dropped after 60 seconds. Each finished download
is logged as `Sent <file name> (<bytes> bytes) to <address>`. If the port cannot be opened, the server logs an error and runs on without it.
There is no encryption: Caelum checks every download against the SHA-256 in the mod list, and sealed packs stay
encrypted in the file itself. The code is `src/TeaservModpackHttp.hh/.cc`, started from
`teaserv_stats::start` (see the [integration map](EXTENSIONS-INTEGRATION.md)).

## Client launcher

Open **Mods**, below Servers in the launcher. **Install** copies a verified ZIP
into `mods` next to Caelum. Installation does not automatically enable a pack;
use its Enable button. ZIPs placed in that folder directly are also listed.
Corrupt ZIPs or packs without valid root metadata show **Invalid** and cannot
be enabled. No archive contents are extracted to the filesystem.

Each ZIP must contain a root `mod.txt`, saved as UTF-8:

```ini
name=My texture and music pack
author=Example Author
website=https://example.com/
version=1.0
region=any
```

`name`, `author`, and `version` are required. `website` is optional. `region`
defaults to `any`; other values are `pal`, `usa`, and `japan`. A mismatching pack
is disabled for the selected disc, including its textures. Its saved preference
is retained for when the matching disc is selected again.

Example ZIP contents:

```text
mod.txt
character_textures.GVM
music/kenkyu_c.adx
texturepack/characters/tex1_128x128_00e114eb45398fde_14.png
texturepack/environment/tex1_128x128_08d779bb4e0904ac_14.dds
```

Outside `texturepack/`, files replace disc files by their basename, ignoring
ASCII case and directories. Rebuild whole archives such as AFS or GVM to replace
their contents. Enabled ZIPs are ordered by filename; the later pack wins a
collision. Within a pack, the last matching ZIP entry wins. Loose mod directories
are not loaded; mods must be packaged as ZIPs.

Files inside `texturepack/`, at any depth, use Dolphin's `tex1_` content-hash
convention. These hashes describe texture bytes, dimensions, palette and format;
they are not guest memory addresses. Identical texture content matches across
PAL/USA/Japan automatically. Differing regional artwork needs its own hashes or
a region-specific pack. Aurora handles PNG, DDS, mip sidecars, palette hashes
and hash wildcards using its existing streaming replacement system.

Enable preferences are local `<pack>.zip.enabled` sidecars in the mods folder.
Use `PSO_MODS` to choose another folder. ZIPs are retained as verified immutable
bytes for the run, so editing a ZIP takes effect on the next launch.

Supported archives: ordinary single-volume ZIP, stored or deflated, up to 1 GiB
compressed and 4 GiB expanded, at most 65,534 entries, 256 MiB per entry and 16 KiB
for metadata. ZIP64, encrypted entries, symlinks, traversal/absolute paths and
duplicate case-insensitive entry names are rejected. Verification checks local
headers, bounds, decompression and every entry's CRC.

## Online play

Local disc-file overrides are blocked before connecting and through already-open
virtual disc handles. Enabled `texturepack/` replacements remain available.
When an offline file mod has already been read, Caelum cold-boots into an online
mode with local file overrides disabled from startup, returning to the title.
Choose Online again after that restart. Selecting Offline in that clean online
mode cold-boots back to normal offline mod loading. A restart also clears any
server gameplay data already read when its session ends. This prevents gameplay
tables cached in guest memory from carrying between mod contexts.

Unmodified Newserv receives a conventional login with an ignored capability
marker, and no mod command is sent unless a server offers the mod protocol.
Teaserv can offer a required pack list. A required pack that is already in the
mods folder (the same SHA-256, under any file name, enabled or not) is used for
the session without asking. For packs not installed yet, Caelum asks Yes/No,
downloads with a progress window, verifies SHA-256 and ZIP contents, and offers
Retry/Cancel on failure. No or Cancel disconnects, saves and returns to the
title. Downloaded packs are installed under their SHA-256 filename, show
"Downloaded from a server" in Mods, and are used only for online sessions that
require them; they stay disabled for offline play unless you enable them there.
The server flow never changes offline enable preferences.

## Teaserv configuration and protocol

Set `CAELUM_MODPACK_MANIFEST` to a UTF-8 manifest file. The default path is
`system/caelum-modpacks.txt`, relative to the server's working directory. With no
file, Teaserv offers an empty list. Use the same manifest on the login and game
server processes. The file begins with `CMOD1` on its own line, followed by
tab-separated lines:

```text
CMOD1
<64 lowercase SHA-256 hex characters><TAB><display name><TAB>https://host/pack.zip
```

Replace `<TAB>` with actual tabs. Get a ZIP's hash with PowerShell
`(Get-FileHash -Algorithm SHA256 -LiteralPath 'pack.zip').Hash.ToLowerInvariant()`.
HTTP and HTTPS are supported; TLS certificates are validated, and HTTPS cannot
redirect down to HTTP. Share links of Google Drive (`drive.google.com/file/d/<id>/view`,
`open?id=`, `uc?id=`, `docs.google.com/uc?id=`, `drive.usercontent.google.com/download?id=`),
Dropbox (`www.dropbox.com/scl/fi/...`, `/s/...`), OneDrive (`1drv.ms/...`,
`onedrive.live.com/...`) and SharePoint (`<tenant>.sharepoint.com/:u:/...`) may be
used as they are, for files shared as "Anyone with the link": Teaserv sends the
link unchanged and the client derives the direct download (`direct_download_url`
in `src/Episode3/Modpacks.hh`; Drive direct endpoint, Dropbox `dl=1`, OneDrive
shares API, SharePoint `download=1`). Folder and Docs links are refused when the
manifest is parsed. Drive and Dropbox limit downloads of popular files, and
Microsoft refuses anonymous API downloads of some personal OneDrive links, so busy servers should host packs on their own web server.
A list is limited to 32 unique packs and 30,000 wire bytes.
The client also bounds downloads to 1 GiB and verifies the full server list
before publishing any session overrides. Interrupted downloads do not install
partial ZIPs. Server installs never create `.enabled` sidecars.

### Card definitions and compatible players

Teaserv loads the effective Episode III card table from the same verified
server-listed packs as Caelum. The original `system/ep3/card-definitions.mnr`
(or `.mnrd`, which takes precedence) is the stock baseline and is never
rewritten by this feature. Do not copy modded definitions over that baseline.

Put each listed ZIP in `system/caelum-modpacks/` (or `CAELUM_MODPACK_DIR`), matching
the SHA-256 in the manifest. Sealed server packs also require their key in the
existing server keys file. On preparation of a new manifest, the server verifies
local ZIP hashes and reads their `PsoCardDataTbl_Base.prs` entries, case-insensitively
in any folder. The last matching entry in the last manifest pack wins, matching
Caelum's whole-file override order; card tables are not merged by ID. Packs with
no card table retain the preceding catalog.

Packs built by the Caelum Modkit carry their card changes in `caelum_cards.bin`
instead (new cards, and the changed bytes of existing ones). The server merges the
file of every listed pack into the winning card table, in manifest order: changes to
existing cards first (a later pack wins), then new cards (an ID already in the table
is skipped). This is what Caelum itself does, so converted mods such as Episode III
Plus play by their own card rules online. Plain and sealed packs both work. The
pack's other rules stay on the client or the server: `deck_check off` in
`caelum_game_rules.txt` does not relax the server's deck verification, and
tournament COM decks still come from `system/ep3/com-decks.json`.

Preparation fails for unavailable,
unreadable or ununlockable packs or invalid tables; it never silently substitutes
stock rules for an unprepared modded catalog. Successfully prepared immutable
catalogs are reused for the same manifest, baseline and keys.

Each Caelum client pins that catalog before the F2 handshake, along with the keys
for that handshake. Once the handshake finishes, B8 sends its pinned definitions.
Games pin their creator's catalog; spectator games pin the watched game's catalog.
Deck validation and battle rules use that game's catalog. This supports new IDs
and changed existing-card stats/abilities without manually installing a second
server card database. Card artwork, models and localized text still come from the
client pack. Entirely new mechanics still need matching engine support.

Stock clients receive the stock index, including the separate trial
index. The server compares gameplay definitions rather than merely the Caelum
login marker. Full/short card names are excluded from this comparison, as the
client B8 refresh retains those four fields. Different rules keep players apart
in game joins/listings, battle tables, spectators, tournament registration and
card trades. Thus an existing-ID stat change also isolates incompatible players,
and clients from before/after a pack-list change cannot silently mix. Identical
rules, including cosmetic-only packs, permit normal cross-play. The original
catalog remains the comparison baseline even when modded catalogs contain new IDs.

Old sessions and games keep their snapshots when the manifest or keys change.
Reconnect to negotiate current packs; return to stock selects the original catalog
for new sessions without rewriting existing games. Decompressed tables must fit
0x36EC0 bytes, IDs must be 1..751, and the compressed B8 update must fit 0x7BF8
bytes. Duplicate IDs, unsupported types and missing/misplaced end markers are
refused before normal Caelum login resumes.

`teaserv check-caelum-modpacks <zip>...` is an added-ID diagnostic, not the
catalog builder or final compatibility decision. `run-static-tests` exercises the
strict catalog loader, real Episode III deck validation, names versus gameplay
changes, pack ordering, encrypted packs, snapshot retention and missing/corrupt
inputs. Code: `Episode3/CaelumCardMods`, `Episode3/DataIndexes`, `ServerState`,
`Client`, `Lobby`, `ReceiveCommands` and `SendCommands`.

### Server modpacks

A server modpack is encrypted and works only on the servers it names (the Caelum project defines
the format). It is listed in
`caelum-modpacks.txt` like any pack; Caelum recognises it from the ZIP.

* **Identity.** Teaserv makes `system/caelum-server-identity.key` on first start
  (or uses `CAELUM_SERVER_IDENTITY`) and logs its public key. Teaserv Admin's
  **Copy Public Key** button (Settings → Caelum modpacks) copies the same key to the
  clipboard at any time, calculated from `system/caelum-server-identity.key`
  (`tools/admin-gui/teaserv_admin/caelum_identity.py`; a `CAELUM_SERVER_IDENTITY`
  file elsewhere is not read). Give that public key to modpack creators; they seal
  packs for it. **Back the file up and keep it
  secret.** Losing it makes every pack sealed for it unusable; another server with
  a copy of it can unlock those packs. Moving the server means moving this file.
* **Keys.** `system/caelum-server-keys.txt` (or `CAELUM_SERVER_KEYS`): one
  `<pack id> <pack key> [name]` line per pack, as `caelum_pack_tool seal` prints
  it; `#` starts a comment. Read at startup and again for every Caelum login.
  Never published, never logged. Teaserv Admin writes it: on **Settings → Caelum
  modpacks** every encrypted ZIP gets a **Server pack key** field (hidden unless
  **Show** is ticked) that takes the key alone or the whole key line the Caelum
  Modkit shows after Build Modpack (**Copy Key Line**). The page checks at once
  that the key opens the pack (the sealed index's tag, as `crypto_aead_unlock`
  does; `teaserv_admin/caelum_serverpack.py`) and says whether the pack lists this
  server's public key. **Save** refuses an encrypted pack without a working key,
  then adds or replaces that pack's line; comments and other packs' lines stay.
  Without the line a Caelum login fails with "The server could not load its
  modpack card data".
* **Handshake.** While a Caelum client is in the mod handshake, it may send one
  `F2` flag `4` (`CSK4`, one-time X25519 key + pack ids). Teaserv answers `F2` flag
  `5` with the keys it holds for those packs, wrapped to the client's key and
  signed with the identity. Anything else (a second request, a malformed one)
  disconnects. Stock clients never see these commands.
* **Card check.** The card-mod cross-play check opens a server modpack's local
  copy (in `system/caelum-modpacks/`) with its key; without a key it counts as
  adding cards.
* The identity file, the keys file and `system/caelum-modpacks/` are in
  `.gitignore`.

Wire extension, native authenticated Episode III sessions only:

* Login 9D/9E bytes at raw offsets `0x1A/0x1B`: `E3 02` advertises mods plus the
  extended media capability. `E3 01` is media-only; stock zeroes
  advertise neither. Proxy and replay sessions never negotiate mods.
* Server command `F2`, flag `1`: manifest text, with ordinary PSO zero padding.
* Client command `F2`, flag `2`, empty payload: every pack verified and activated.
* Client command `F2`, flag `3`, empty payload: decline/cancel/failure.
* Teaserv holds normal login completion until the acknowledgment. It disconnects
  on cancellation or unexpected commands while waiting, and allows 30 minutes
  for the prompt/download flow. No F2 command is sent to stock or media-only clients.

The shared parser is `pso_recomp/shared/mod_protocol.hpp`, mirrored in Teaserv
as `src/Episode3/Modpacks.hh`. Keep these byte-for-byte synchronized.

## Extra lobbies

A pack can add online lobbies after the 20 stock ones. It holds the lobby's
scene files and a root `caelum_lobbies.txt`, one lobby per line:

```text
# lobby number, scene stem, based-on lobby, teleporter name
20 map_cardlobby06 15 LOBBY-CARD06
```

* Lobby numbers run from 20 to 63. The number is also the lobby's place in the
  server's lobby list, so the server's numbers must match.
* The scene stem names `Scene/<stem>n.rel`, `c.rel`, `.gvm`, `.tam`, `s.gj`,
  `s.gvm` and `s.njm`. A copy of a card lobby's seven files is a valid start.
* The based-on lobby (0-19; 15-19 are the card lobbies) gives the object set
  (teleporters, counters, tables) when the pack has no `SET/<stem>o.dat`.
* The name is shown in the teleporter menu, after LOBBY-CARD05. The stock rows are
  upper case. It is the rest of the line (optionally in quotes), up to 40 characters.
* The scene stem is 3-23 characters: letters, digits and `_`. A lobby whose
  `Scene/<stem>n.rel` is not in an active pack is skipped (logged).
* The file is at most 64 KB.

The lobbies appear only on a server that lists them. Teaserv reads
`system/caelum-lobbies.txt` (or the file named by `CAELUM_LOBBIES`), one
`<lobby number> <name>` per line (names up to 32 characters, file up to 16 KB),
numbers from 20 without gaps:

```text
20 LOBBY-CARD06
```

Put the pack in the server's mod list (`system/caelum-modpacks.txt`) as well.
Teaserv lists the extra lobbies, and lets players join them, only after a
client has accepted that list (E3/02 + F2). Stock clients and other servers see
the usual 20 lobbies. A malformed `caelum-lobbies.txt` is logged at startup, and the
server then runs without extra lobbies. A missing file (including a wrong
`CAELUM_LOBBIES` path) silently means no extra lobbies. Extra lobbies have
the fixed lobby IDs 0xCAE00000 + number, so game IDs are the same with or
without them.
