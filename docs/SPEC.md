# FFB Co-op.exe — specification

What `FFB Co-op.exe` does, the data it reads, and the decisions Martin took about it. Written from
the agreed design of 2026-09-25 (Martin's brief plus his picks in the lead pane that morning); the
design is agreed, and this file records it rather than reopening it. Where the brief is silent and
this spec had to pick a behaviour, the pick is marked **(spec default)** and listed under
[Defaults this spec chose](#defaults-this-spec-chose); Martin reviewed that list on 2026-09-25,
accepted six and overruled one.

## Why

Players run `mewcoop_loader.exe`, which works only for Mewgenics. A second Steam game is planned
soon. One download, `FFB Co-op.exe`, works out which game it sits next to and fetches the right mod.

## Terms

- **Game folder** — the folder `FFB Co-op.exe` sits in. The player puts it next to the game's exe.
- **Package folder** — the subfolder `FFB Co-op\` inside the game folder. Everything the launcher
  downloads for a game lives there and nowhere else.
- **Package** — the files a game's manifest lists: that game's mod and the launcher that starts it.
- **Package launcher** — the exe inside the package that FFB Co-op.exe starts (for Mewgenics,
  `mewcoop_loader.exe`).

## The flow

The same exe serves every game. There is no Steam lookup and no game menu: the folder decides.

1. **Fetch `https://ffbcoop.com/games.json`** — once per start (from the mirror `dl.ffbcoop.com` when
   ffbcoop.com stalls, [Two names](#two-names), #64). It carries both the launcher's own
   update block and the list of games. Its signature, `games.json.sig`, is fetched beside it and
   checked before a byte of games.json is read ([Signatures](#signatures), #21); a missing or wrong
   signature is handled like an invalid file, so there is no self-update. So is a signed games.json that
   names itself as another file, or names a launcher older than the running one (#23).
2. **Self-update.** If the `launcher.version` in games.json is newer than the running exe's own
   version resource, download `launcher.url`, check its size and sha256 against the `launcher`
   block, replace the running exe and restart it with the same command line. This ports the
   approach of mewgenics-coop's `loader/mewcoop_update.cpp` (`update_check`: rename the running
   image aside, move the new file into place, relaunch), with its MIT notice and attribution. A
   download that fails its checks replaces nothing, and the current exe carries on with a one-line
   warning **(spec default)**. A restart must never loop: the restarted exe that finds itself
   current does not update again, and one that fails to replace itself carries on as it is. When
   Windows refuses to start the new exe with error 225 (blocked as a virus or unwanted software), the
   warning says that a virus scanner blocked the update and that the old version is still running (#75).
   The same goes for a file move in the update, for a package file that cannot be replaced (step 4) and
   for a package launcher that will not start (step 5): with error 225 the line names the file and says
   that a virus scanner blocked it (#80).
3. **Find the game.** Look in the game folder for the `exe` of every entry in `games`
   (case-insensitive, the folder itself only, no subfolders).
   - **Exactly one match** — that is the game. Carry on.
   - **None** — the [none screen](#no-game-found).
   - **More than one** — the [two-games screen](#more-than-one-game-found). It should not happen.
4. **Download or update the package** into the package folder from the game's `manifest`, as set
   out under [Package download](#package-download). Uninstalling is deleting `FFB Co-op.exe` and the
   package folder; nothing is written anywhere else.
5. **Start the package launcher** — `FFB Co-op\<launcher>` — with the game exe's full path as its
   first argument, followed by every argument `FFB Co-op.exe` itself was given, unchanged and in
   order. Its working directory is the package folder **(spec default)**. When the game's
   `steam_appid` is above 0, the package launcher is started with `SteamAppId` and `SteamGameId` set
   to it in its environment, and the game it starts inherits them; otherwise it gets FFB Co-op.exe's
   environment unchanged (#28). A genuine Steam copy started outside Steam restarts itself through
   Steam, and the restarted game has no mod; with `SteamAppId` set it does not restart
   (mewgenics-coop#627). Then FFB Co-op.exe exits without waiting for it.

If step 1 fails — no answer, or a games.json that is unsigned, badly signed, signed for another address,
older than the running launcher or invalid — the launcher follows [Offline](#offline) instead of steps 2–4.

`FFB Co-op.exe --version`, with `--version` as its only argument, prints the version line and exits
0 before step 1: no network, nothing read or written in the folder. With any other argument beside
it, `--version` is passed on to the package launcher like the rest (#6).

`FFB Co-op.exe --report`, with `--report` as its only argument, runs the [Report a bug](#report-a-bug) screen
instead of steps 1–5: no games.json fetched, no self-update, no package update, no game started. With any other
argument beside it, `--report` is passed on to the package launcher like the rest (#51).

## games.json

Served at `https://ffbcoop.com/games.json`, UTF-8 JSON, without the site cookie (and at
`https://coopmods.com/games.json`, the same file, and copied to the mirror
`https://dl.ffbcoop.com/ffbcoop/games.json`: [Two names](#two-names)).

### Example

```json
{
  "schema": 1,
  "signed_as": "games.json",
  "launcher": {
    "version": "1.0.0",
    "url": "https://ffbcoop.com/launcher/FFB%20Co-op.exe",
    "sha256": "9f2c4e1a7b3d5f60812a4c6e8b0d2f4a6c8e0b2d4f6a8c0e2b4d6f8a0c2e4b6d",
    "size": 412160
  },
  "games": [
    {
      "id": "mewgenics",
      "name": "Mewgenics",
      "exe": "Mewgenics.exe",
      "steam_appid": 686060,
      "manifest": "https://mewgenics.ffbcoop.com/update/manifest.json",
      "launcher": "mewcoop_loader.exe"
    }
  ]
}
```

The sha256 and size above are illustrative; the publish script (#7) writes the real ones from the
bytes it uploads.

### Validation, field by field

games.json is valid only when every rule below holds. One broken rule makes the whole file
invalid — the launcher never acts on part of a file. An invalid file is handled like an unreachable
server, with its own message ([Offline](#offline)) **(spec default)**. The one exception is a game's optional
`logs` block ([The logs block](#the-logs-block), #49): a block that breaks one of its own rules costs that game its
bug report, and the rest of the file stands.

| Field | Type | Rule |
|---|---|---|
| (top level) | object | Must parse as JSON and be an object. Unknown keys, here and in every object below, are ignored, so a later schema can add fields without breaking older launchers. |
| `schema` | integer | Required. Must be `1`. Any other value is invalid: the file is in a format this launcher does not know. |
| `signed_as` | string | What the file is (#23): `"games.json"` on the public channel, `"dev games.json"` on the dev one. A string when present; may be absent in the copy kept in `FFB Co-op\`, which an older launcher wrote. A **fetched** games.json without it, or naming anything else, is refused ([Signatures](#signatures)). |
| `launcher` | object | Required. |
| `launcher.version` | string | Required. `MAJOR.MINOR.PATCH`, each part a non-negative decimal integer without a sign; compared part by part as numbers (`1.10.0` is newer than `1.9.0`). |
| `launcher.url` | string | Required. An absolute `https://` URL. |
| `launcher.sha256` | string | Required. Exactly 64 hex digits; compared without regard to case. The downloaded bytes must hash to it. |
| `launcher.size` | integer | Required. At least 1. The download must be exactly this many bytes. |
| `games` | array | Required. At least one entry. |
| `games[].id` | string | Required. 1–32 characters from `a-z`, `0-9` and `-`. Unique across `games`. |
| `games[].name` | string | Required. Not empty. Shown to the player; never used as a path. |
| `games[].exe` | string | Required. A [plain file name](#network-file-name-rule) ending in `.exe` (any case). Unique across `games`, compared without regard to case. |
| `games[].steam_appid` | integer | Required. At least 0; `0` means not known yet. Above 0, the package launcher is started with `SteamAppId` and `SteamGameId` set to it ([The flow](#the-flow), step 5); `0` leaves its environment as it is. |
| `games[].manifest` | string | Required. An absolute `https://` URL. |
| `games[].launcher` | string | Required. A [plain file name](#network-file-name-rule) ending in `.exe`. Must also be the `name` of one of that manifest's files, marked required — checked once the manifest is fetched. |
| `games[].logs` | object | Optional. Where that game's logs are, for a bug report ([The logs block](#the-logs-block), #49). Its own rules never make the file invalid: a block that breaks one gives that game no report, and the rest of the file stands. |

### The logs block

Added by #49, on Martin's pick (2026-11-30 20:52, Ledung question #1506, d2: "a — In games.json (recommended)";
Decision on Magto/ffbcoop-server#80): a game's log locations live in games.json, so a new game's logs need no launcher
release, and they are as trusted as the manifest URL beside them because the file is signed. Launchers before it
ignore the block (unknown keys).

```json
"logs": {
  "kind": "launcher-v1",
  "upload": "https://logs.ffbcoop.com/launcher/v1/upload",
  "files": [
    {"in": "{package}\\logs", "match": "mewcoop_trace_*.log", "what": "trace"},
    {"in": "{package}\\logs", "match": "mewcoop_boot.log", "what": "boot", "tail_kb": 256},
    {"in": "{appdata}\\Glaiel Games\\Mewgenics\\*\\logs", "match": "crash_*.txt", "what": "crash"},
    {"in": "{appdata}\\Glaiel Games\\Mewgenics\\logs", "match": "crash_*.txt", "what": "crash"},
    {"in": "{wer}", "match": "AppCrash_Mewgenics.exe_*\\Report.wer", "what": "crash"}
  ]
}
```

| Field | Type | Rule |
|---|---|---|
| `kind` | string | Required. The upload protocol. This launcher knows `launcher-v1` (the shared launcher route of Magto/ffbcoop-server#80, Martin's d3 b); any other kind means no report for that game. |
| `upload` | string | Required. An absolute `https://` URL. |
| `files` | array | Required. At least one entry. |
| `files[].in` | string | Required. Backslash-separated parts. The first is one of the roots `{package}`, `{appdata}`, `{localappdata}`, `{locallow}`, `{wer}`, whole and in that case; every other part is a [plain file name](#network-file-name-rule) once each `*` in it counts as a letter, with no `{` or `}`. So: no `..`, no `.`, no drive, no `/`, no empty part, no absolute path. `*` in a part matches any run of characters. |
| `files[].match` | string | Required. One or more parts by the same rule as the parts of `in` after the root; the last names files, any before it subfolders. |
| `files[].what` | string | Required. `trace`, `boot` or `crash`. |
| `files[].tail_kb` | integer | Optional, 1 to 65536 (64 MiB, the largest single file a report takes): only the file's last `tail_kb` KiB are sent. Absent: all of it. |

The roots: `{package}` is the package folder of the exe that reads the block (`FFB Co-op\` for FFB Co-op.exe,
`FFB Co-op dev\` for the dev exe, never the other's); `{appdata}`, `{localappdata}` and `{locallow}` are the user's
Roaming, Local and LocalLow AppData folders; `{wer}` is each of `ReportArchive` and `ReportQueue` under
`%ProgramData%\Microsoft\Windows\WER\` and under `%LOCALAPPDATA%\Microsoft\Windows\WER\`. Names are compared
without regard to ASCII case.

**What a report offers** (the #80 plan, section 2). Only the folders the rules name are read, and no file is opened
to decide. Listed: every file a rule matches (a folder of that name is not a file, and a symbolic link or junction is followed
neither as a file nor as a folder, so the walk stays under its root), each once, last written no more than
7 days ago, newest first, at most 10. Ticked by default: the newest trace listed; every crash listed whose last write is
no earlier than one minute before that trace was created (none when no trace is listed); every boot log listed, its
last `tail_kb` KiB. Only what is listed is ticked: the limit of 10 comes first. A folder that is missing or cannot be read lists nothing and is no error.

**What a report sends** (#50; the #80 plan, section 3; the wire is Magto/ffbcoop-server `modules/launcher-logs`, README
"The protocol"). Each ticked file is read (a boot log's last `tail_kb` KiB only; at most 64 MiB of one file), and this
PC's user profile folder (with `\`, `/` or `\\` between its parts), user name and computer names are replaced by
`<home>`, `<user>` and `<computer>`, a name only as a whole word, ASCII letters without regard to case. The names are
looked for in UTF-8 and also in the bytes of this PC's ANSI code page (`CP_ACP`), so a log written in either encoding
is scrubbed; a name the code page cannot hold is skipped in that form. A file that
starts with the UTF-16LE byte order mark, as Report.wer does, is turned into UTF-8 first. Each file is then gzipped on
its own and named as the route takes it: its shown name with any character other than letters, digits, `.`, `_` and
`-` made `_`, then `.gz` (`.txt.gz` when it is not a `.log` or `.txt`), at most 96 characters; a crash is
`mewcoop_gamecrash_<name>` for Mewgenics (the route takes a Mewgenics file whose name starts `mewcoop_`) and
`gamecrash_<name>` for any other game; a second name the same without regard to case gets `-2`. All of it goes in one
`POST` to the block's `upload` URL with `X-Game` (the game's id), `X-Files` and, when the player wrote one, `X-Note`,
the files back to back. Before anything is sent the launcher refuses more than 20 files, more than 30 MiB packed and
a note over 500 characters. A `200` gives the player's code; every other answer, and no answer, gives one plain line,
and nothing is sent again by itself: the player decides.

### The game manifest

`games[].manifest` points at a per-game update manifest in the format the Mewgenics loader already
reads:

```json
{ "signed_as": "mewgenics manifest", "version": "76.0.0", "wire": 34,
  "files": [ { "name": "mewcoop.dll", "size": 4194304, "sha256": "…", "required": true } ] }
```

(Values illustrative.)

Mewgenics already publishes it (mewgenics-coop `tools/ship.py` runs `tools/publish_site.py`),
cookie-free, so Mewgenics needs no new server paths. Each file is downloaded from the manifest's
own URL with the last path segment replaced by the file's name — the rule mewgenics-coop's loader
uses (`sibling_path`), so `…/update/manifest.json` gives `…/update/mewcoop.dll`.

| Field | Rule |
|---|---|
| `signed_as` | `"<games[].id> manifest"`, e.g. `"mewgenics manifest"` (#23). A string when present; may be absent in the kept `FFB Co-op\manifest.json`. A **fetched** manifest without it, or naming another game, is refused ([Signatures](#signatures)). The Mewgenics loader ignores it. |
| `version` | Required string, `N` or `X.Y.Z`. Shown to the player; the launcher does not compare it (see Package download). |
| `wire` | Read by the Mewgenics mod, not by FFB Co-op.exe. Ignored. |
| `files` | Required array, at least one entry. |
| `files[].name` | Required. A [plain file name](#network-file-name-rule). Unique within `files`, compared without regard to case. |
| `files[].size` | Required integer, at least 1. |
| `files[].sha256` | Required. Exactly 64 hex digits, compared without regard to case. |
| `files[].required` | Optional boolean, default `true`. |

A manifest that breaks any rule is rejected whole, and nothing is downloaded from it. Before any of
those rules, its signature `<manifest URL>.sig` must check out ([Signatures](#signatures)).

## Package download

1. For each file in the manifest, hash the copy in the package folder if there is one. A file whose
   sha256 already matches is left alone **(spec default: every file is compared by hash; the
   manifest's `version` decides nothing)**.
2. A file marked `"required": false` is kept present and current exactly like a required one: it
   is fetched on a fresh install too (Martin's pick: "Always fetch"). Only a failure is treated
   differently — see step 3. This **differs on purpose** from the Mewgenics loader's own rule, which
   never fetches `mewcoop_ui.swf` into an install that lacks it: every player who switches to
   FFB Co-op.exe starts with an empty package folder ("Start fresh"), so under the loader's rule
   nobody installing through FFB Co-op.exe would ever get the optional files.
3. Every file that differs is downloaded to `<name>.new` in the package folder, checking size and
   sha256 as it arrives. A required file that fails either check is deleted, and **nothing** is
   replaced. An optional file that fails is deleted and dropped from this run with a one-line
   warning naming it; the required files are still replaced, and the start is not blocked.
4. Only once every file has arrived and checked are the `.new` files moved over the old ones
   (replace in place). A file that cannot be replaced — usually because the game is running and
   holds it open — leaves the old file where it was and says which file and why.
5. After a failed download or replace, the launcher continues as in [Offline](#offline): it starts
   the installed package with a one-line warning if every required file is present, and otherwise
   shows the error and waits for a key **(spec default)**.

A good (signed and valid) games.json is also saved as `FFB Co-op\games.json` once the game is found, so a later
offline start knows which exe names to look for **(spec default)**. After a good update the game's
manifest is kept the same way, as `FFB Co-op\manifest.json`, so an offline start knows every
required file of the package (#6).

After every good update the launcher also keeps `FFB Co-op\Report a bug.cmd`, which starts it with `--report`
([Report a bug](#report-a-bug), #51): written when it is missing or says something else, left alone otherwise.

## Signatures

Added by #21. The sha256 values in games.json and in a manifest catch a broken download, not a
hostile server: whoever controls ffbcoop.com or coopmods.com, its web server or its DNS could publish new bytes and
a matching hash. So both files are signed offline, with a key that is in no repo and not on the
server, and FFB Co-op.exe checks the signature before it reads the file. games.json carries the
launcher's own sha256, and the manifest the sha256 of every package file, so the signatures cover the
exe and the package too.

### Format

- **Algorithm:** ed25519 (RFC 8032), raw: no wrapper format, no key id.
- **Signature file:** `<file>.sig`, served beside the file — `https://ffbcoop.com/games.json.sig`,
  and for a manifest its URL with `.sig` appended (a query or fragment dropped first):
  `https://mewgenics.ffbcoop.com/update/manifest.json.sig`.
- **Content:** the 64-byte signature over the **exact bytes** of the file as served, written as 128
  hex digits (the publish side writes lowercase and a newline; the launcher accepts either case and
  trailing whitespace, nothing else).
- **The signed file is unchanged.** games.json and the manifest keep their format, so a launcher or
  loader that does not check signatures reads them as before.
- **The file names itself (#23).** A signature covers bytes, not an address, so each signed file says
  what it is in a top-level `"signed_as"` string, inside the signed bytes: `"games.json"` (public),
  `"dev games.json"` (dev channel), `"<games[].id> manifest"` for a game's manifest. The name is per game,
  not per channel: the dev games.json may point at a game's public manifest. Readers that do not check
  it ignore it like any unknown key. The rule is `games_json_signed_as` and `manifest_signed_as`, in
  `src/signature.h` and `tools/signing.py`.
- The same format signs mewgenics-coop's update manifest (Magto/mewgenics-coop#553), with the same
  key.

### What the launcher does

| Case | games.json | A game's manifest |
|---|---|---|
| `.sig` signs the file under a trusted key | read and acted on as today | read and acted on as today |
| `.sig` missing (any HTTP status but 200), not 128 hex digits, signed by another key, or the file changed by even one byte | refused: one warning line, **no self-update**, the installed version starts ([Offline](#offline)) | refused: one warning line, nothing downloaded, **no file in the game folder changes** (not even the kept games.json), the installed version starts |
| `.sig` gets no answer at all (transport failure) | as unreachable | as unreachable |
| Signed, but `signed_as` missing or not the name asked for (#23): another channel's games.json, another game's manifest | refused like an unsigned file | refused like an unsigned file |
| Signed with the name asked for, but by a key that may not sign that name (#23, [Where the keys live](#where-the-keys-live)): a game's own key on games.json or on another game's manifest | refused like an unsigned file | refused like an unsigned file |
| Signed, but `launcher.version` is **lower** than the running launcher's (#23): an old games.json served again | refused like an unsigned file | (not checked; see Not covered) |

The warning reads `ffbcoop.com sent a file without a valid signature (<reason>) -- starting the
installed version.`, where `<reason>` is one of `games.json is not signed: <sig URL> said HTTP <n>`,
`games.json: the signature is not 128 hex digits`, `games.json: the signature does not match`, or the
same three with `the manifest` for `games.json`. With nothing installed it is the not-installed
screen with that prefix ([Offline](#offline)).

A file signed for another address reads `ffbcoop.com sent a signed file meant for another address
(<reason>) -- starting the installed version.`, where `<reason>` is `games.json is signed as "<name>", not
"games.json"`, `games.json does not say which file it is (no "signed_as")`, or the same two with `the manifest`
and `"<id> manifest"`. A file signed by a key that may not sign its name reads `ffbcoop.com sent a file signed
by a key that may not sign it (games.json is signed as "games.json" by a key that may sign only "tab
manifest") -- starting the installed version.`, the same with `the manifest` for a manifest. An old games.json reads `ffbcoop.com sent an older games.json (launcher <listed>, this is
<running>) -- starting the installed version.` A launcher compares the listed version with its own and
nothing else: a build newer than the published one (a local build, a dev exe not yet published) refuses
the live games.json the same way and starts its installed package until a newer one is published.

The copies kept in `FFB Co-op\` for offline starts are written only after their signature checked,
and are not checked again: they are on the player's own disk.

### Where the keys live

- **Public keys:** compiled into FFB Co-op.exe from `src/trusted_keys.h`, one row per key and name:
  `{"<64 hex digits>", "<name>"},`. The name is a `signed_as` the key may sign, or `"*"` for every name
  (#23, Martin's decision on #43, 2026-11-12: "a — Do it in this PR"). A file is accepted only when a
  listed key signed it **and** one of that key's rows allows its `signed_as`; the launcher checks this
  after the name (`check_may_sign`). Today the list holds two rows: Martin's key made 2026-10-01, for
  every name: `43706304f0fae090f7a2afd96e06d207ab193ea52a527d6576073ce281b30a59`, `"*"`; and the
  They Are Billions co-op key (Simon's) for its own manifest only:
  `1283a33131f8652a3d75b124f5658d5cb7cc0c628e03243951dc9af8fb81e839`, `"theyarebillions manifest"`.
- **A game's own key** may sign that game's manifest and nothing else: its row is
  `{"<key>", "<games[].id> manifest"}`, e.g. `"tab manifest"`, never `"*"`. So it can never sign
  games.json (which decides the launcher's self-update and every game's manifest address) or another
  game's manifest. To add one: the game's maintainer makes the key pair and keeps the private half,
  as the private key below is kept; Martin adds the row in a PR; it reaches players with the next
  launcher release, like a rotation's step 1. From that release on, that game's manifests may be signed
  with either key. A key that may sign two names has two rows.
- **Private key:** 32 raw bytes (the ed25519 seed) in `~/.config/coopmods/signing.key` on
  magto-mini, where the publish runs, mode 600 in a mode-700 folder, with an offline backup in Martin's password
  manager (Martin's decision, 2026-10-01: "yes, I like your suggestion where it should live"; magto-mini since the
  old Tubal-Cain retired, Martin 2026-11-30 21:44, #52: "a — The Mac mini for both"). Martin puts it there himself;
  no session copies it. It is in no repo, never on the server and never in the build VM. `COOPMODS_SIGNING_KEY`
  names another path.
- **Signing:** `tools/signing.py` (needs Python `cryptography`). `tools/publish.py` signs games.json
  with it and refuses to publish without the key, or with a key whose public key is not in
  `src/trusted_keys.h`. `python tools/signing.py sign <file>` writes `<file>.sig` for anything else,
  such as a manifest; `verify` checks one. Both read the rows: `sign` refuses a file whose `signed_as`
  the key may not sign (a file with no `signed_as` only with a `"*"` key), and `verify` says BAD for it,
  as the launcher would refuse it. A publish's live-manifest check applies the same rule.

### Rotation

1. Make the new key pair. Add its public key to `src/trusted_keys.h` **beside** the old one, and
   publish that launcher, signed with the **old** key. Every launcher in the field updates to it and
   now trusts both.
2. Wait until the launchers that matter have updated (the old key keeps signing meanwhile).
3. Switch `~/.config/coopmods/signing.key` to the new key; re-sign games.json and every manifest.
4. In a later launcher, drop the old key from `src/trusted_keys.h`.

A launcher only ever learns a key by self-updating, so a launcher that skips step 1 (too old, never
updated) refuses everything signed by the new key from step 3 on and keeps starting its installed
version; it needs a fresh download of FFB Co-op.exe. If the private key leaks, the attacker can sign
anything the launcher trusts until step 4 ships, so a leak means doing all four steps at once and
telling players to download FFB Co-op.exe again.

### Transition

**A launcher without the check is already in the field.** FFB Co-op.exe 0.1.0, built before #21,
has been served from coopmods.com since 2026-09-25: `games.json` advertises launcher 0.1.0
(586752 bytes) and `launcher/FFB%20Co-op.exe` answers it (observed by the #22 review, 2026-10-01
23:25). Players holding it must reach the first signing version by self-update, and this is how:

- **v1 (`1.0.0`) is the first signing version** (#24). A launcher compares versions only, so a
  signing build still numbered 0.1.0 would never reach a 0.1.0 player; 0.1.0 stays the unnumbered
  preview, and v1 is the first public version. `tools/publish.py --release 1` refuses an exe that is
  not 1.0.0, and its comparison with the live games.json refuses a lower version and the same
  version with different bytes ("bump the version").
- **0.1.0 never asks for a signature.** games.json keeps its format and the signature is a separate
  file, so 0.1.0 reads a signed games.json exactly as an unsigned one.

The release order, and what a 0.1.0 launcher and a signing launcher see at each step:

| Step | A 0.1.0 launcher | A signing launcher |
|---|---|---|
| 1. The coopmods.com site block serves `/games.json.sig` without a cookie (`site/README.md`). Until it does, `tools/publish.py` refuses to upload. | No change: it never fetches the `.sig`. | (none exists yet) |
| 2. mewgenics-coop publishes `manifest.json.sig` beside its manifest, signed with this key (Magto/mewgenics-coop#553). | No change: it never fetches the `.sig`. | (none exists yet) |
| 3. `tools/publish.py --release 1` publishes the signing FFB Co-op.exe as v1 (`1.0.0`): the exe, then `games.json.sig`, then games.json. | On its next start it reads the new games.json, sees the higher version, downloads the exe, checks its size and sha256, replaces itself and restarts as the signing version. Before games.json is renamed it still sees the old games.json and stays as it is, to update on the next start. | From then on: games.json and the Mewgenics manifest are checked and accepted, and the flow is as before. |

If step 3 ran before step 2, the 0.1.0 launchers would still update in step 3, but the signing
version they became would refuse the unsigned Mewgenics manifest. An installed player would get the
old mod with the warning on every start, and a new player the not-installed screen, until step 2.
Step 2 therefore comes first.

**The Mewgenics loader** (`mewcoop_loader.exe`) reads the same manifest and ignores the `.sig`
beside it until mewgenics-coop#553 teaches it to check.

**The names (#23).** A launcher from #23 on refuses a fetched games.json or manifest without its
`signed_as`, so every file it reads must carry one before it is published. Launchers before #23 and the
Mewgenics loader read the field as an unknown key and ignore it, so adding it changes nothing for them.
The order:

| Step | A launcher before #23 (v1–v3) | A launcher from #23 on |
|---|---|---|
| 1. mewgenics-coop's `tools/publish_site.py` (`write_manifest`) writes `"signed_as": "mewgenics manifest"` into the Mewgenics manifest, public and dev, and signs it as before. | No change: it ignores the key. | (none published yet) |
| 2. `tools/publish.py --release N` publishes the #23 launcher. It writes `"signed_as": "games.json"` into games.json itself, and refuses to upload until every listed game's live manifest is signed by a trusted key and says `"<id> manifest"`, so step 1 cannot be skipped. | Reads games.json, ignores the new key, sees the higher version and updates itself, as in every release. | Reads both names and goes on as before. |

A second game is listed in games.json only after step 2, with its manifest carrying `"<id> manifest"`
from its first publish. They Are Billions is the first one (#67), listed from release 4 on, the first public release that
trusts its key. A v3 launcher reads that games.json, updates itself to 4.0.0 before it looks for a game, and the
restarted v4 installs They Are Billions; a v3 whose self-update fails refuses the They Are Billions manifest, since it
does not know the key that signs it, changes nothing in the folder and tries the update again on its next start.
Mewgenics on a v3 is unaffected. The dev channel follows the same order: `publish.py --dev` writes
`"dev games.json"` and `"<id> manifest"` into what it publishes, and checks every listed manifest it does
not publish itself the same way, reading a `/dev/` one with the dev password from `FFB_DEV_PASSWORD`.
Without the password it names those manifests in a warning and does not check them (a dev exe from #23 on
refuses one without its name, with the warning above).

### Not covered

- **Wrong address** — closed by #23 across games and channels' games.json, and a game's own key signs only its own manifest; a game's dev and public manifest carry the same name, so either can be served at the other's address.
- **Replay** — closed by #23 for a games.json naming an older launcher; an older manifest of the same game, or an older games.json naming the same launcher, is still accepted (an older package would install).
- **The launcher's own exe** carries a signature of another kind, which Windows reads and the launcher does not:
  [The exe's signature](#the-exes-signature).

## The exe's signature

Added by #71 (Martin, 2026-12-29, Ledung question #3562: "Start now, sign on the Mac mini"). From 6.0.0 on,
`FFB Co-op.exe` and `FFB Co-op - dev.exe` are Authenticode-signed, so Windows names their publisher.

- **Made by** Azure Artifact Signing, on magto-mini, after the build and its tests and before the Defender scan and the
  publish (`tools/authenticode.py`; `site/README.md`, "Signing the exe"). Only the file's digest goes to the service. The
  client secret is never in the build VM.
- **Time-stamped by Microsoft.** The certificates last three days; the stamp shows that the signature was made within
  them, which keeps it valid afterwards.
- **What is published is the signed file.** games.json's sha256 and size, the Defender scan and the upload are all of the
  signed bytes. `tools/publish.py` refuses, on both channels, an exe that is not signed, was changed after signing, is not
  time-stamped, or is not by the publisher that `EXPECTED_PUBLISHER` in `tools/authenticode.py` names. That is the id
  Artifact Signing gives our certificate profile, the same in each new certificate; while it is not set, nothing passes.
  For the public exe Windows in the build VM must call the signature valid too.
- **Still provable from the source.** A signature is the only thing added: taken off again, it leaves the file
  `tools/vm_release_build.sh` built, whose sha256 that script prints (`tools/authenticode.py check --unsigned-sha256`).
  The tests that read the built exe read the unsigned one.
- **The launcher does not check it.** A self-update is checked as before, by the sha256 in the ed25519-signed games.json
  ([Signatures](#signatures)), so an unsigned 5.0.0 updates to a signed 6.0.0.
- **What players see:** the publisher's name in the file's properties and where Windows asks about the program. Edge or
  SmartScreen can still warn about a new version until enough people have downloaded it.

## Dev channel

Added by #26, for trying a build before it reaches every player. Martin, 2026-10-02 20:05 (mewgenics-coop lead
pane): "do a seperate self-updating dev chanel that gets the exe from a passworded site on coopmods.com. And it will
be me and budda to start with. … I want it to update flawlessly like the real ffb coop does. Could they live in the
same folder and the dev files just ends up in ~/ffb coop dev/ ?"

### One source, two exes

`FFB Co-op - dev.exe` is the same source as `FFB Co-op.exe`, built with one switch (`FFB_DEV_CHANNEL`, the
`ffb_coop_dev` target). It is opt-in (Martin, 2026-10-02 21:51, "Opt-in (Recommended) — FFB_BUILD_DEV defaults OFF; only a
dev build (-DFFB_BUILD_DEV=ON) needs the password. Plain build and release exe never touch the secret."): configured
with `-DFFB_BUILD_DEV=ON`, `cmake --build build --config Release` makes both; a plain build makes `FFB Co-op.exe`
alone. The switch changes only the values in
this table (`src/channel.cpp`) and the names and version in `src/ffb_version.h`; the flow, the signature check, the
self-update and the package update are the same code.

The dev games.json names its launcher and manifests under `https://ffbcoop.com/dev/` (#74), the one place a dev exe
sends the dev password. Until #74 it named them on `coopmods.com/dev/` (#35, Martin 2026-10-24 16:40: "We need the
2.0.1 mod launcher to be able to self update"), because a dev exe up to 2.0.1 sends the dev password only to
`https://coopmods.com/dev/`. **#74 ends that: a dev exe up to 2.0.1 no longer updates itself.** It still reads the
dev games.json under the old name, gets HTTP 401 on the launcher and on Mewgenics' manifest named in it, and starts
what it has installed; it is replaced by hand with a newer `FFB Co-op - dev.exe`. A dev exe from 2.0.2 on sends the
password to `https://ffbcoop.com/dev/` and updates as before. Martin, 17:11 2026-12-28 (lead pane on magto-mini, #74):
"And I think we can remove coopmods.com from the exe (doubble check that with the relevant managers)".

| | `FFB Co-op.exe` | `FFB Co-op - dev.exe` |
|---|---|---|
| games.json | `https://ffbcoop.com/games.json` | `https://ffbcoop.com/dev/games.json` |
| Its own update | `https://ffbcoop.com/launcher/FFB%20Co-op.exe` | `https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe` |
| A game's manifest | whatever games.json names (Mewgenics: `https://mewgenics.ffbcoop.com/update/manifest.json`; They Are Billions: `https://tab.ffbcoop.com/update/manifest.json`) | whatever the dev games.json names (Mewgenics: `https://ffbcoop.com/dev/mewgenics/manifest.json`) |
| Package folder | `<game folder>\FFB Co-op\` | `<game folder>\FFB Co-op dev\` |
| Password | none | the shared dev password, below |
| Version | `N.0.0` (vN) | `N.0.D`: dev build D, D at least 1 (`FFB_DEV_BUILD`) |
| Title and first line | `FFB Co-op vN`, `FFB Co-op N.0.0` | `FFB Co-op - dev vN`, `FFB Co-op - dev N.0.D` |

### Side by side in one game folder

Both exes sit next to the game's exe. Martin asked for "~/ffb coop dev/"; the folder is `FFB Co-op dev\` inside the
game folder, beside `FFB Co-op\`, as the issue's first Done bullet puts it. The dev exe reads and writes only
`FFB Co-op dev\` (the package and the kept games.json and manifest.json) and its own
`FFB Co-op - dev.exe.new` / `FFB Co-op - dev.old.exe` during a self-update. It never reads or writes `FFB Co-op\`:
offline with only the public package installed it says it is not installed rather than start the public one. The
public exe never fetches a URL under `https://ffbcoop.com/dev/` and never reads `FFB Co-op dev\`;
`tools/publish.py` refuses a public games.json that points under `/dev/`, and one that names coopmods.com at all (#74).

### The same rules

Everything above holds for the dev exe with the dev values: games.json and every manifest checked against the same
trusted keys before a byte is read, signed with the same key by the same `tools/signing.py` (no paid certificate);
the same validation; self-update only to a strictly newer version, with the size and sha256 checked, through the
`.new` swap, restarting once; offline, unsigned or invalid starts the installed dev package with one warning, or
shows the not-installed screen. The error screens name `FFB Co-op - dev.exe` where the public ones name
`FFB Co-op.exe`.

The dev exe sets `MEWCOOP_NOUPDATE=1` in the environment the package launcher inherits. The dev exe is the package's
updater; the Mewgenics loader's own update reads the public manifest and would put the public build back over the
dev one (`MEWCOOP_NOUPDATE` is the loader's existing switch for that, mewgenics-coop `loader/mewcoop_loader.cpp`).

### The dev password

Martin, 2026-10-02 21:28 (lead pane, Decision comment on #26): "Lets do no login or if we can only use a password",
then picked **"One shared password"**: "No user name and no prompt: the shared password is built into the dev exe and
checked by the server for /dev/." This replaced the per-person login first proposed here.

- **One credential.** Everything under `https://ffbcoop.com/dev/` (and `https://coopmods.com/dev/`, the same folder) is behind HTTP Basic auth with the one user name
  `dev` and the shared password, checked by Caddy's `basic_auth` against a bcrypt hash in the site block
  (site/README.md, "The dev channel"). The dev exe never asks for anything and stores nothing.
- **Built in at build time only.** The password is never in the repo, an issue, a PR or a log. The dev exe's build
  reads it from outside the repo (`FFB_DEV_PASSWORD`, the file named by `FFB_DEV_PASSWORD_FILE`, or
  `~/.config/coopmods/ffb-dev-password`; magto-mini keeps it there and hands it to the build VM for one build at a
  time, #52) into a header in the build tree; with none, the
  build fails rather than make a dev exe with no credential. Only a dev build (`-DFFB_BUILD_DEV=ON`) reads it; the
  plain build and the public exe have no password at all.
- **Every fetch** of a URL that starts with `https://ffbcoop.com/dev/`, exactly as written, carries
  `Authorization: Basic …`, and only those: never the public URLs, never another host -- `https://coopmods.com/dev/`,
  the same folder under the server's old name, included (#74) -- never plain http, and never through a redirect.
- **A refused password** (games.json answers HTTP 401): the installed dev package starts with `ffbcoop.com refused
  the dev password (HTTP 401) -- starting the installed version.`, or the not-installed screen with that prefix.
- **What it costs:** the password sits in every copy of the dev exe, so anyone holding the exe can read it out.
  There is no per-person revoke; a leaked password is replaced, and every dev exe already out there then needs the
  new one dropped in by hand once.

Getting the first copy: Martin hands it over, or download `https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe`
in a browser (user `dev`, the shared password); from then on it updates itself.

### Publishing

`python tools/publish.py --dev` (site/README.md, "The dev channel"). It puts the dev exe and/or a dev package under
`/opt/downloads/ffb-coop-site/dev/` and nowhere else, signed with the same key, and refuses an exe that is not a dev
version (so a release exe never lands on the dev channel, and `--release` refuses a dev exe), a version lower than the
live dev one, and any upload while `https://ffbcoop.com/dev/games.json` does not answer 401 without the password.

## Network file-name rule

Every name that arrives over the network and becomes a file name — `games[].exe`,
`games[].launcher`, `files[].name` — must be a **plain file name**:

- not empty, and at most 255 characters;
- no `/`, `\` or `:`, none of `<` `>` `"` `|` `?` `*`, and no control character (U+0000–U+001F
  or U+007F);
- not `.` or `..`, and no `..` anywhere in it;
- no leading or trailing space and no trailing `.` (Windows strips them silently);
- not a Windows reserved device name (`CON`, `PRN`, `AUX`, `NUL`, `CONIN$`, `CONOUT$`, `CLOCK$`,
  `COM1`–`COM9`, `LPT1`–`LPT9`, and `COM¹`–`COM³`, `LPT¹`–`LPT³` with superscript digits), in
  any case, with or without an extension, and with or without spaces before the extension
  (`nul .txt` is the device too).

A name that breaks the rule makes the file that carries it invalid (games.json or the manifest),
and the launcher says which name it rejected. Downloaded files are only ever written inside the
package folder; nothing from the network is ever written beside the game exe or anywhere else.

## Error screens

Each screen is console text. Where it says "waits for a key", it prints `Press any key to exit.`
and waits, so a double-clicked console window does not vanish before the player reads it.

### No game found

```
Could not find a FFB modded game in <game folder>
Looking for: Mewgenics.exe
Put FFB Co-op.exe next to the game's exe and start it again.
```

The `Looking for:` line lists every `games[].exe`, comma-separated. Waits for a key, exits 1.

### More than one game found

```
Found more than one FFB modded game in <game folder>: <exe>, <exe>
FFB Co-op.exe can only serve one game per folder.
```

Waits for a key, exits 1. It should not happen.

### Offline

Martin's pick: "Run installed, warn (Recommended)".

- **Server unreachable, package installed** — the game is found from `FFB Co-op\games.json`, every
  required file of the package is present, so the launcher prints one line and starts it:
  `Could not reach ffbcoop.com -- starting the installed version.` No key press.
- **Server unreachable, no package yet** (no `FFB Co-op\games.json`, or a required file missing):
  `Could not reach ffbcoop.com, and FFB Co-op is not installed in <game folder> yet. Connect to the
  internet and start it again.` Waits for a key, exits 1.
- **games.json or the manifest invalid** — the same two cases, with
  `ffbcoop.com sent a file this version cannot read (<reason>)` in place of `Could not reach
  ffbcoop.com`.
- **games.json or the manifest unsigned or badly signed** — the same two cases, with
  `ffbcoop.com sent a file without a valid signature (<reason>)` ([Signatures](#signatures)).

## Report a bug

Added by #51, on Martin's pick (2026-11-30 20:52, Ledung question #1506, d1: "a — A "Report a bug" shortcut in the
FFB Co-op folder (recommended)"; Decision on Magto/ffbcoop-server#80). The launcher is a console program with no
window, so until the parked redesign the entry is a command-line switch and a console screen (the #80 plan,
section 2).

**How a player gets there.** After every good package update the launcher keeps `Report a bug.cmd` in the package
folder (`FFB Co-op dev\` for the dev exe). Double-clicking it runs the exe one folder up, by the name it has now
(a browser's `FFB Co-op (1).exe` included), with `--report`:

```
@echo off
rem Kept by FFB Co-op: opens the Report a bug screen.
chcp 65001 >nul <nul
"%~dp0..\FFB Co-op.exe" --report
```

**The screen.**

1. The game is found in the game folder from the games.json the last start kept in the package folder; nothing is
   fetched to list the logs. No kept games.json: `Report a bug needs FFB Co-op set up in <game folder> first.` and
   `Start FFB Co-op.exe once with the internet on, then try again.` No game, or two: the
   [none](#no-game-found) and [two-games](#more-than-one-game-found) screens. A game with no valid
   [logs block](#the-logs-block): `<game>'s co-op mod cannot send bug reports from here yet.`
2. `Report a bug -- <game>`, the host the logs go to, then the logs the block finds, listed and ticked as
   [What a report offers](#the-logs-block) says, one line each:
   `  [x]  1  mewcoop_trace_20261130-201455.log  (mod trace, 3.2 MB, 12 min ago)`. The size is what is sent
   (`last 256 KB` for a boot log's tail); the age is from now, so the screen needs no time zone. None found:
   `No <game> logs from the last 7 days were found.` and a key wait.
3. The player types a number and Enter to tick or untick that file, and the list is shown again; Enter alone goes
   on; `Q` quits at once with `Nothing was sent.` and exit 0, no key wait. Enter with nothing ticked says
   `Nothing is ticked -- tick a number, or Q to quit.` and sends nothing. Anything else typed is one line and the
   list again.
4. The ticked files are packed as [What a report sends](#the-logs-block) says. A file that cannot be read or is
   over 64 MiB, or a set over 30 MiB packed, is one line and back to the list.
5. `What happened? (optional, your Discord name too if you like):` and a `> ` prompt. The note is folded as the
   route folds it; over 500 characters it is cut to its first 500 whole characters, and the screen says so.
6. `Sending N files (X packed) to <host>...`, one upload. Stored: `Sent. Your code is MEW-7KQ2-H9TB -- put it in
   your bug report.`, the code put on the clipboard (or a line saying to copy it), a key wait, exit 0. Anything
   else: the one line for that answer, `To try again, start Report a bug again.`, a key wait, exit 1. Nothing is
   sent twice by itself.

When input ends before the player chose (a pipe, a closed console), nothing is sent and the exit is 1.

## The Mewgenics package

Today's `mewcoop_loader.exe`, `mewcoop.dll` and `mewcoop_ui.swf`, under the same names. **Never
rename them**: every installed loader (v72 and older) accepts only those three names from the
manifest (the name allowlist in `update_check`, mewgenics-coop `loader/mewcoop_update.cpp`), and
the loader finds `mewcoop.dll` by name next to itself (`loader/mewcoop_loader.cpp`).

- The loader already takes the game path as its first argument, so it may need no change; a hand
  test from `FFB Co-op\` confirms it (the mewgenics-coop v76 item under [Issue cut](#issue-cut)).
- The mod reads `mewcoop.json` beside `mewcoop.dll` (`src/core/mewcoop_config.cpp`), that is, in
  `FFB Co-op\`.
- The loader keeps self-updating from the same manifest; started by FFB Co-op.exe right after a
  package update, that is a no-op.
- **No settings carry-over** (Martin's pick: "Start fresh"). A player switching from the standalone
  loader sets up `FFB Co-op\mewcoop.json` again, and the Mewgenics changelog must say so.

They Are Billions' package brings its own launcher, `FfbTab.Launcher.exe`. How it puts the mod into the game is its
own business; FFB Co-op.exe only starts it.

## Server layout

| What | Where |
|---|---|
| Host | the server `ffbcoop.com` and `coopmods.com` resolve to; it serves a placeholder at the root |
| Web server | Caddy, in a container named `caddy` |
| `https://ffbcoop.com/games.json` | games.json — served **without** the cookie |
| `https://ffbcoop.com/games.json.sig` | its signature ([Signatures](#signatures)) — served **without** the cookie |
| `https://ffbcoop.com/launcher/FFB%20Co-op.exe` | the launcher's own update — served **without** the cookie |
| `https://mewgenics.ffbcoop.com/update/manifest.json` and its sibling files | the Mewgenics package, already published by mewgenics-coop, already cookie-free; `manifest.json.sig` beside it from mewgenics-coop#553 |
| `https://tab.ffbcoop.com/update/dev/manifest.json` and its sibling files | the They Are Billions dev package, listed in the dev games.json; published and signed by the They Are Billions co-op repo with its own key, `manifest.json.sig` beside it; not behind the dev password |
| `https://tab.ffbcoop.com/update/manifest.json` and its sibling files | the They Are Billions public package, listed in the public games.json since #67 (Martin, coop-board thread 21: "Dev channel first, release 4 after it's tested"); published and signed the same way, cookie-free. The mirror `dl.ffbcoop.com` does not serve it, so a stalled download has no second host |
| `https://ffbcoop.com/dev/…` | the [dev channel](#dev-channel) (#26): its games.json and `.sig`, `launcher/FFB Co-op - dev.exe`, and `<game id>/manifest.json`, its `.sig` and its files -- behind the shared dev password |

The Caddyfile is a single-file bind mount: **never `sed -i` it** (that replaces the inode and the
container keeps the old file). Edit it in place — open read/write, write, truncate — then
`docker exec caddy caddy reload --config /etc/caddy/Caddyfile`. The cookie gate and its exceptions
work as in mewgenics-coop's `site/README.md`: each cookie-free path is named in the site block.
The publish script and the coopmods.com site block are #7.

### Two names

Added by #35. Some players' ISPs block the name coopmods.com (a player could only download with a VPN, then played
co-op fine without one), so FFB Co-op.exe moved to ffbcoop.com: Martin, 2026-10-24 12:29, "please look into doing
that". The one server answers to both names with the same files, the same `/dev/` password and the same handlers:
`ffbcoop.com`, `www.ffbcoop.com` and `mewgenics.ffbcoop.com` beside `coopmods.com`, `www.coopmods.com` and
`mewgenics.coopmods.com`. coopmods.com keeps serving, because launchers 1.0.0 and older and Mewgenics mod versions
up to v125 read it (#74).

- **The exe knows ffbcoop.com only (#74).** A URL -- in the code, in games.json or in a manifest -- is fetched
  exactly as written. From #35 the exe carried a table that turned a URL on the old name into its ffbcoop.com form,
  and from #64 it asked coopmods.com itself no more (Martin, 2026-12-20 20:50, Ledung question #2886, "Drop it:
  ffbcoop.com, then dl.ffbcoop.com"). #74 removed the table: neither `FFB Co-op.exe` nor `FFB Co-op - dev.exe` holds
  the text "coopmods.com" (`tests/test_exe_text.cpp` reads both built files and fails when one does), a URL on that
  name is any other host's -- asked as written, with no mirror and no dev password -- and no list we publish names it:
  `tools/publish.py` refuses a games.json or a dev manifest that would hold the text. The public lists named only
  ffbcoop.com hosts already; the dev games.json moved with #74 ([Dev channel](#dev-channel)).
- **The download mirror, `dl.ffbcoop.com`** (#64, option C of the Russian-download design; the mirror itself is
  Magto/ffbcoop-server `modules/download-mirror`). When ffbcoop.com stalls on a file -- **no data for 15 s at any
  point of it, before the first byte or mid-transfer** -- or does not answer at all, that one file is fetched again,
  from its start, from the mirror. The mirror serves a byte-identical copy of the public download sets, one folder
  per host: `https://ffbcoop.com/games.json`, its `.sig` and `/launcher/<file>` at `https://dl.ffbcoop.com/ffbcoop/…`,
  and `https://mewgenics.ffbcoop.com/update/<file>` at `https://dl.ffbcoop.com/mewgenics/update/<file>`. Nothing is
  re-signed: the `.sig`, sha256, size and `signed_as` checks run on the mirror's bytes exactly as on ffbcoop.com's.
  Automatic, with no setting (Martin, #2886: "Automatic, no setting").
- **Never to the mirror:** the dev channel (anything under `https://ffbcoop.com/dev/`), any URL the mirror does not
  serve, and any HTTP status: a 404 or a 401 is the server's answer and is not retried. A file that stalled halfway
  is started again only by a receiver that throws away what it had (the package's `.new`, the self-update's
  download, games.json and the manifests in memory), so no byte is ever counted twice. A host that stalled is not
  asked again for the rest of that start while the mirror serves the file, so a throttled line costs its 15 s once.
- **The console names the host each file came from**: `[*] games.json from ffbcoop.com`, `[*] mewcoop.dll from
  dl.ffbcoop.com`, one line per file, with `(HTTP <status>)` after it when that was not 200; and `[!] ffbcoop.com
  stalled on games.json -- fetching it from dl.ffbcoop.com` when a host stalls. The self-update says `self-update:
  downloaded from <host>`, and `self-update: ffbcoop.com stalled -- fetching the exe from dl.ffbcoop.com`.
- **Error screens name ffbcoop.com.**
- `tools/publish.py` writes and checks ffbcoop.com URLs, and site/games.json.in names the Mewgenics manifest on
  `mewgenics.ffbcoop.com` and the They Are Billions one on `tab.ffbcoop.com`.

## Versions

Release N is "vN" to players and the site, and `N.0.0` in `src/ffb_version.h`, the version resource
and games.json's `launcher.version` (#24; decided by Martin 2026-10-01): v1 is `1.0.0`, then v2, v3, …
The console window's title is `FFB Co-op vN`; the first printed line stays `FFB Co-op N.0.0`.

## Constraints

- Existing players' standalone loader keeps working; there is no forced migration.
- The file is `FFB Co-op.exe`. Its version resource has FileDescription and ProductName
  "FFB Co-op". Its icon is the FFB brand icon by Jals, the transparent bunny, a copy of mewgenics-coop
  `res/brand/ffb.ico` (its #2523; the navy bunnycorn until #39, the blue-backed FFB icon until 2.0.3).
- Windows only, MSVC via CMake, like mewgenics-coop; it builds in the `win11-build` VM on magto-mini
  (`BUILD_HOST` in `docs/agents/LEAD-CONFIG.md`, #48).
- A release build is repeatable (#76): two builds of one commit with `tools/vm_release_build.sh`, always in the
  VM folder `C:\src\ffb-coop-release`, give the same sha256, before they are signed (#71). The exe holds a fingerprint of its content where
  the build time would be. Another folder or another compiler version can give another file.

## Testing

**Unit** (tier `code`): the folder finder and the update code as plain functions — an empty folder,
one match, two matches, a malformed games.json, a package file with a bad sha256, a network file
name with a path in it. Every validation rule above is a case, the logs block's among them, and what a report
offers is tested in temporary folders (#49), and the Report a bug screen over typed lines, a fake clipboard and a
fake upload (#51). The signature check: valid, missing,
wrong key and a tampered byte, on games.json and on a manifest (#21).

**By hand** (tier `manual`, Windows): in the Mewgenics folder it downloads the package and the game
starts with co-op; in an empty folder the "Could not find" message stays until a key press; offline
with a package installed it starts with the warning.

## Issue cut

In `Magto/ffb-coop`, in this order: #2 first; then #3, #4 and #5 in parallel; then #6; then #7.

| # | What |
|---|---|
| #1 | This spec and the process adoption |
| #2 | Scaffold: CMake console exe `FFB Co-op.exe`, version resource and icon, a unit-test target, CI |
| #3 | games.json parser and game-folder finder, with tests |
| #4 | Package download into `FFB Co-op\` from a game manifest (sha256, safe replace, plain-name check), with tests |
| #5 | Self-update of FFB Co-op.exe (port from mewgenics-coop's update code, MIT notice and attribution) |
| #6 | Start the package launcher; the none, two-games and offline screens |
| #7 | Server: the coopmods.com block in Caddy serving `/games.json` and `/launcher/` cookie-free; the publish script |

In `Magto/mewgenics-coop`, with v76: hand-test the loader from `FFB Co-op\` with the path argument;
a changelog line telling players to switch (and that settings start fresh); a download link for
FFB Co-op.exe on the site. A loader fix only if the test shows one is needed.

## Decisions

Martin's picks, 2026-09-25, in the lead pane, quoted exactly:

- **Repo:** "Magto/ffb-coop, own board (Recommended)"
- **Settings:** "Start fresh"
- **Offline:** "Run installed, warn (Recommended)"

Later, quoted exactly:

- **Versions** (2026-10-01 23:27, mewgenics-coop lead pane, #24): "file it as an ffb-coop card for
  the v1 release and prio it" — the signing launcher ships as v1, `1.0.0` on the wire ([Versions](#versions)).
- **Dev channel** (2026-10-02 20:05, mewgenics-coop lead pane, #26): "do a seperate self-updating dev chanel
  that gets the exe from a passworded site on coopmods.com. And it will be me and budda to start with."
  ([Dev channel](#dev-channel)).
- **Dev password** (2026-10-02 21:28, lead pane, #26): "Lets do no login or if we can only use a password", then
  "One shared password" — one password built into the dev exe, no user name, no prompt
  ([The dev password](#the-dev-password)).

## Defaults this spec chose

The brief does not settle these; the spec picked the behaviour marked **(spec default)** above.
Martin reviewed the list on 2026-09-25 (recorded on PR #13): he accepted six — "Accept all six
(Recommended)" — and overruled number 5 with "Always fetch".

1. A self-update that fails its checks is not fatal: the running exe carries on with a warning. **Accepted.**
2. An invalid games.json or manifest is handled like an unreachable server, with its own message. **Accepted.**
3. A good games.json is kept as `FFB Co-op\games.json`, so an offline start can find the game. **Accepted.**
4. Package files are compared by sha256 one by one; the manifest's `version` decides nothing. **Accepted.**
5. ~~A `"required": false` file is only updated, never fetched fresh (the Mewgenics loader's rule).~~
   **Overruled — Martin's decision:** "Always fetch". Optional files are kept present and current
   like required ones, fetched on a fresh install too; a failed optional download warns and does
   not block the start (Package download, steps 2–3).
6. A failed download or replace falls back to the offline behaviour. **Accepted.**
7. The package launcher starts with the package folder as its working directory. **Accepted.**
