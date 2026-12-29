# ffbcoop.com -- what FFB Co-op.exe reads

The server answers to two names with the same files (#35): `ffbcoop.com`, `www.ffbcoop.com` and
`mewgenics.ffbcoop.com` share one Caddy block each with `coopmods.com`, `www.coopmods.com` and
`mewgenics.coopmods.com` (the web-infra manager, 2026-10-24). FFB Co-op.exe and `tools/publish.py` use ffbcoop.com;
coopmods.com keeps serving for launchers 1.0.0 and older and for Mewgenics mod versions up to v125; a launcher from
#74 on does not know that name, and no list published here names it (`docs/SPEC.md`, "Two names"). The blocks below
are shown under their coopmods.com names, as they were first deployed.

Three things, all served WITHOUT a cookie, because `FFB Co-op.exe` has no password to send:

| URL | File on the server | Written by |
|---|---|---|
| `https://ffbcoop.com/games.json` | `/opt/downloads/ffb-coop-site/games.json` | `tools/publish.py` |
| `https://ffbcoop.com/games.json.sig` | `/opt/downloads/ffb-coop-site/games.json.sig` | `tools/publish.py` (#21) |
| `https://ffbcoop.com/launcher/FFB%20Co-op.exe` | `/opt/downloads/ffb-coop-site/launcher/FFB Co-op.exe` | `tools/publish.py` |

Every other path on either name answers the placeholder text `Mewgenics Coop -- coopmods.com`. What the
launcher does with games.json and its signature is `docs/SPEC.md` (the signature: "Signatures"); the Mewgenics package itself is not here but at
`https://mewgenics.ffbcoop.com/update/` (and `mewgenics.coopmods.com`), published by mewgenics-coop (`tools/publish_site.py`).

## Server

- The server `coopmods.com` and `www` resolve to; `HOST` in `tools/publish.py` is how to reach it.
- Web server: Caddy, container `caddy`, its Caddyfile bind-mounted from the host (`$CADDYFILE` below;
  `/etc/caddy/Caddyfile` in the container). Host `/opt/downloads` is `/downloads` in the container.
- The site block. It **replaces** the `coopmods.com` placeholder block that was there before; it is
  not a second block beside it:

```
# FFB Co-op launcher: games.json and the launcher's own update, served WITHOUT a cookie --
# FFB Co-op.exe has no password to send. Everything else keeps the placeholder.
coopmods.com, www.coopmods.com {
    root * /downloads/ffb-coop-site
    @launcher path /games.json /games.json.sig /launcher/*
    handle @launcher {
        header Cache-Control "no-store"
        file_server
    }
    handle {
        respond "Mewgenics Coop -- coopmods.com" 200
    }
}
```

`Cache-Control: no-store` so a launcher never reads a games.json older than the exe it points at. A file
dropped anywhere else under `ffb-coop-site/` is not served: the matcher names `/games.json`,
`/games.json.sig` and `/launcher/*` only, and `publish.py`'s temporary `.upload-*` files sit outside both.

### Editing the Caddyfile

It is a **single-file bind mount: never `sed -i` it**, and never replace it with an editor that writes a
new file and renames it over the old one. Either replaces the inode, and the container keeps reading the
old file. Instead:

1. `cp "$CADDYFILE" "$CADDYFILE.bak-<date>"`
2. change it in place: open read/write, write, truncate (Python `open(p, "r+")`, `seek(0)`, `write`,
   `truncate()`), and check `stat -c %i` shows the same inode as before;
3. `docker exec caddy caddy validate --config /etc/caddy/Caddyfile`, and only when it passes
4. `docker exec caddy caddy reload --config /etc/caddy/Caddyfile`.

If validate fails, **first** put the backup back, in place, the same way as step 2 (read the `.bak`,
then `r+`, `seek(0)`, `write`, `truncate()`, and check the inode), and only then work out what went
wrong. The live file is already edited at that point: left as it is, Caddy fails to start at the next
container restart and takes Matrix and every other site down with it.

**Before the first signed publish (#21)** the live site block needs `/games.json.sig` added to the
`@launcher` matcher, as above, by the steps here; until then a launcher cannot fetch the signature and
refuses games.json, and `tools/publish.py` refuses to upload.

Content changes (games.json, its signature, the exe) need no reload. Touch no other site block in that file: it also
serves Matrix, mewgenics.coopmods.com, patreon, logs and other sites.

## Publishing

The publish runs on magto-mini, from this clone or a worktree of it, and signs there (#52; Martin, Ledung question
#1516 on magto-mini, 2026-11-30 21:44: "a — The Mac mini for both"). The private key is magto-mini's
`~/.config/coopmods/signing.key`, which Martin puts there himself; no session copies a key. Homebrew's Python has no
`cryptography`, so the publish runs with the venv `/Volumes/dev/venvs/ffb-coop-publish` (made with
`python3 -m venv /Volumes/dev/venvs/ffb-coop-publish && /Volumes/dev/venvs/ffb-coop-publish/bin/pip install cryptography`).
The exe comes from the `win11-build` VM: the public exe through `tools/vm_release_build.sh [--commit <sha>]` (default
`HEAD`, which must be on origin), the dev exe through `tools/vm_dev_build.sh` (below, "The dev channel").
`tools/vm_release_build.sh` (#76) builds the commit twice from nothing in one fixed folder, `C:\src\ffb-coop-release`,
fails if the two files differ or a test fails, and puts the exe in `build/unsigned/FFB Co-op.exe` here. Signing it
("Signing the exe", below) makes `build/Release/FFB Co-op.exe`, which the publish takes. To check a published exe against
its source, run the build on the release's commit and give the sha256 it prints to `tools/authenticode.py check FILE
--unsigned-sha256 HEX` (6.0.0 and later; the VM's compiler must be the one that built it). The build does not scan the
exe for viruses; the publish does ("The Defender scan", below).

```
/Volumes/dev/venvs/ffb-coop-publish/bin/python tools/publish.py --release N --dry-run   # check everything, write site/games.json, upload nothing
/Volumes/dev/venvs/ffb-coop-publish/bin/python tools/publish.py --release N             # the real thing (SHIP_CMD)
```

Release N is v1, v2, ...: `src/ffb_version.h` must say `N.0.0` (rebuild after changing it), and games.json
then carries `"N.0.0"` (docs/SPEC.md, Versions). v1 is `--release 1`.

The games list comes from `site/games.json.in` (edit that to add a game); the `launcher` block is written
from the bytes of `build/Release/FFB Co-op.exe` -- its sha256, its size and the FileVersion in its version
resource. games.json is signed into `site/games.json.sig` with the private key in `COOPMODS_SIGNING_KEY`,
else `~/.config/coopmods/signing.key` (`tools/signing.py`; it needs Python `cryptography`). The script
refuses, and uploads nothing, when:

- `tools/doc_rules.sh` or `tools/scan_rules.sh` fails or is missing;
- the exe has no version resource, or its FileVersion and ProductVersion differ, or `--version` differs;
- the exe is not signed, was changed after it was signed, has no time stamp or is not by the expected publisher
  ("Signing the exe", below; on a `--dry-run` too), or Windows in the VM does not call its signature valid;
- the exe's version is not a release version `N.0.0` (N at least 1), or `--release N` is given and the exe
  is not `N.0.0`, or N is not a release number (1, 2, 3, ...);
- the resulting games.json breaks a rule in `docs/SPEC.md` (or `games.json.in` carries its own `launcher`);
- the signing key is missing (a `--dry-run` only warns and writes no `.sig`), unreadable by its owner only,
  not 32 raw bytes, or not one of the keys in `src/trusted_keys.h`;
- `https://coopmods.com/games.json.sig` answers the placeholder: the site block does not route it yet;
- Microsoft Defender flags the exe, or could not scan it ("The Defender scan", below; a `--dry-run` refuses a flagged
  exe too, and only warns when there was no scan);
- the live games.json has a newer launcher version, or the **same version with different bytes** --
  installed launchers compare versions only, so a rebuilt exe needs a new version to reach anyone.

The exe goes up first, then games.json.sig, then games.json: each to a temporary name, sha256-checked on
the server, then renamed into place, so a launcher reading mid-publish is never sent to bytes that are not
there (between the last two renames a launcher may see the new signature beside the old games.json; it
refuses that once and starts its installed version). Last it fetches all three over https with no cookie
and checks them against what it published, the signature against `src/trusted_keys.h`.

Until the first publish there is no games.json on the server (a 404). That is deliberate: the spec
requires a `launcher` block and at least one game, so there is no valid empty placeholder, and the
launcher treats a 404 like an unreachable server.

Tests: `python -m unittest discover -s tests -p "test_*.py"` (no network, no exe needed). CI runs them
in the `doc-rules` check, and `ctest` runs them as `test_publish`, `test_defender_scan` and `test_authenticode`.

### Signing the exe (#71)

What it is and why: `docs/SPEC.md`, "The exe's signature". After the build, on magto-mini, with the publish's Python:

```
/Volumes/dev/venvs/ffb-coop-publish/bin/python tools/authenticode.py sign         # build/unsigned/ -> build/Release/
/Volumes/dev/venvs/ffb-coop-publish/bin/python tools/authenticode.py sign --dev   # the dev exe
/Volumes/dev/venvs/ffb-coop-publish/bin/python tools/authenticode.py check "build/Release/FFB Co-op.exe" --unsigned-sha256 HEX
```

- **The client secret** comes in the environment variable `AZ_CLIENT_SECRET`: never in a file here, on a command line or
  in the VM. By hand: `read -rs AZ_CLIENT_SECRET && export AZ_CLIENT_SECRET`, paste it, press Enter, and
  `unset AZ_CLIENT_SECRET` afterwards. Never type the value in the command itself. Which account signs is in magto-mini's `~/.config/coopmods/azure-signing.json`
  (mode 600: `client_id`, `tenant_id`, `endpoint`, `account`, `certificate_profile`). This repo is public: none of those
  values go in it, in an issue or in a PR.
- **When it stops** (no secret, a login or a signature that is refused, a result that fails its check) it says why, exits
  1, and there is no exe in `build/Release/`: it deletes the one there before it starts.
- **The expected publisher** is `EXPECTED_PUBLISHER` in `tools/authenticode.py`. To find it, or after the certificate
  profile was made anew, run `sign --test IN OUT` on any unsigned 64-bit exe: it prints who signed and the id to put there.
- **Java and jsign** are in `/Volumes/dev/tools/ffb-codesign/` (another folder: `FFB_CODESIGN_TOOLS`), nothing is
  installed system-wide. To make the folder again, download these two, check their sha256, and unpack the first into
  `temurin-jre-21.0.13.1+2/` (`tar -xzf FILE -C temurin-jre-21.0.13.1+2 --strip-components 1`) and put the second in
  `jsign-7.7/`. A new version needs its new name, and for jsign its sha256, in `tools/authenticode.py`:

| What | From | sha256 |
|---|---|---|
| Eclipse Temurin JRE 21.0.13.1+2 | <https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jre_aarch64_mac_hotspot_21.0.13.1_2.tar.gz> | `848feb1906c7de79de4f8391636042193fbd46eff86e26299506c4656f62c260` |
| jsign 7.7 | <https://github.com/ebourg/jsign/releases/download/7.7/jsign-7.7.jar> | `61045bff112a523422fc0a8aa90b45c3606666608ad07b180809adc25dea4db1` |

`tools/defender_scan.py FILE` also prints what Windows itself says of a file's signature. Give it public exes only.

### The Defender scan (#73)

Before it signs or uploads, a public publish sends the exe's bytes to the `win11-build` VM (a light `vmbook` booking,
under a minute when the VM is up), updates Defender's definitions there and scans them (`tools/defender_scan.py`). Only a
proven clean scan passes: see the script's docstring for all it asks, among them that Defender catches the harmless
EICAR test text in the same run. A flagged exe goes to Martin; no Defender exclusion is added to get past it (Martin,
Ledung question #3490 on magto-mini, 2026-12-28). To scan a file by hand: `python3 tools/defender_scan.py FILE`. The dev
exe is not scanned: it holds the dev password, and a dev build leaves no copy of that in the VM.

### The daily scan

The published launcher is scanned again once a day with new definitions (Martin, Ledung question #3491 on magto-mini,
2026-12-28: "a — Every day"), because Defender flagged 4.0.0 four days after it was published:

```
python3 tools/defender_scan.py --live --if-due   # scan it unless today's scan is done; say the result again if it is
python3 tools/defender_scan.py --status          # the last result, no scan; exit 2 when there is none from today
```

Exit 0 is clean, 1 flagged (the detection is named), 2 not scanned. Results are kept in
`/Volumes/dev/data/ffb-coop-launcher-scan/` (`last.json`, `log.jsonl`). It must be started from a Ledung session on
magto-mini: macOS does not let a launchd job read `/Volumes/dev`, where this clone and `vmbook` are. Nothing in this
repo starts it.

## The dev channel (#26)

`FFB Co-op - dev.exe` reads everything under `https://ffbcoop.com/dev/`, **behind one shared password** (HTTP Basic
with the one user `dev`, Caddy's `basic_auth`). The server answers the same folder, behind the same password, at
`https://coopmods.com/dev/`; only a dev exe up to 2.0.1 asks there, and it no longer updates itself (#74). The password is built into the dev exe; there is no prompt and no user
name to type. What the dev exe does with it is `docs/SPEC.md`, "Dev channel".

**Where the password lives.** Only outside every repo: on magto-mini in `~/.config/coopmods/ffb-dev-password`
(one line, mode 600). It never goes in a repo, issue, PR or log. The dev exe's build reads it
(`cmake/dev_password.cmake`) from, in order: the environment variable `FFB_DEV_PASSWORD`, the file named by
`FFB_DEV_PASSWORD_FILE`, then `~/.config/coopmods/ffb-dev-password` under `HOME` or `%USERPROFILE%`. The dev exe is
opt-in (Martin, 2026-10-02 21:51): only a build configured with `-DFFB_BUILD_DEV=ON` makes it and reads the password,
and with none of them that build fails ("FFB Co-op - dev.exe needs the dev channel's shared password"). The plain
build, and the release exe, never touch it.

**Building the dev exe** (#52): on magto-mini, `tools/vm_dev_build.sh [--commit <sha>]` (default `HEAD`, which must be
on origin). In one `vmbook` booking it sends the `win11-build` VM the build script with the password as ssh's standard
input; the VM reads it into `FFB_DEV_PASSWORD` for the build step only and builds in a throwaway worktree,
`C:\src\ffb-coop-devbuild`. The exe comes back to `build/unsigned/FFB Co-op - dev.exe` here, checked by sha256, for
`tools/authenticode.py sign --dev`, which makes the `build/Release/FFB Co-op - dev.exe` that `tools/publish.py --dev`
takes (#71); signing sends the file's digest, never the file with its password. Then, built or not, the VM deletes that worktree and searches for the password (as text,
as UTF-16 and as the generated header's `\xNN` escapes) in every file written under `C:\src`, the user profile and
`C:\Windows\Temp` since the job began, and in every file of any age in its clone `C:\src\ffb-coop` and in the
profile's `.config`; it first proves the search finds the password in the build tree, so a clean result means
something. Any file still holding it fails the run, and so does a VM clock more than 5 minutes off the mini's. One
file is let through: the Mewgenics ship keeps its own copy in the profile's `.config\coopmods\ffb-dev-password`, and
the search names that exact file as `KNOWN` (#88); a copy anywhere else, beside it too, still fails the run. The
password never goes on a command line or into any output or log, and nothing but the build writes it in the VM: the
build itself must put it into the generated header, the objects and the exe in the throwaway folder, which lives only
for that job and is deleted before the search (deleted NTFS blocks are not overwritten). Files it cannot read (locked
by Windows), folders it cannot list and files over 512 MB are named or counted, not searched. It ends with
`build exit B · copy exit C · sweep exit S`, all 0 on success.
Changing the password means a new hash on the server, then a new dev exe built and published with the new one. A dev
exe already out there carries the old password, so it cannot fetch that update: it starts what is installed with a
one-line warning, and its owner drops the new dev exe in by hand once.

| URL | File on the server | Written by |
|---|---|---|
| `https://ffbcoop.com/dev/games.json` and `.sig` | `/opt/downloads/ffb-coop-site/dev/games.json` and `.sig` | `tools/publish.py --dev` |
| `https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe` (the URL the dev games.json names, #74) | `/opt/downloads/ffb-coop-site/dev/launcher/FFB Co-op - dev.exe` | `tools/publish.py --dev` |
| `https://ffbcoop.com/dev/<game id>/manifest.json`, `.sig` and its files | `/opt/downloads/ffb-coop-site/dev/<game id>/…` | `tools/publish.py --dev --package <game id> <folder>` |

### What a deploy must do (not done yet)

The lead's deploy session, by the Caddyfile steps under "Editing the Caddyfile" above (backup, edit in place, check
the inode, validate, reload):

1. **Hash the shared password**, at deploy time, from the lead's file, without it ever being on a command line:
   `{ cat ~/.config/coopmods/ffb-dev-password; echo; } | ssh root@89.167.37.21 docker exec -i caddy caddy hash-password`.
   The `echo` adds the line ending `caddy hash-password` needs on a pipe (the file has none; without it Caddy stops at
   `EOF` and prints no hash). The bcrypt hash it prints goes in the block below and nowhere else; the password itself
   is never stored on the server.
2. **Add the `/dev/*` handle** to the `coopmods.com` block, before the final `handle`:

```
coopmods.com, www.coopmods.com {
    root * /downloads/ffb-coop-site
    @launcher path /games.json /games.json.sig /launcher/*
    handle @launcher {
        header Cache-Control "no-store"
        file_server
    }
    # The dev channel (#26): FFB Co-op - dev.exe and dev packages, one shared password.
    handle /dev/* {
        basic_auth {
            dev <bcrypt hash of the shared dev password>
        }
        header Cache-Control "no-store"
        file_server
    }
    handle {
        respond "Mewgenics Coop -- coopmods.com" 200
    }
}
```

   On a Caddy older than 2.8 the directive is spelled `basicauth`; `caddy validate` says which.
3. **Make sure no other site serves these files.** The same Caddyfile serves Matrix, mewgenics.coopmods.com, patreon,
   logs and others from the same `/downloads` mount; a block whose `root` is `/downloads` or `/downloads/ffb-coop-site`
   would serve the dev files without the password on its own host, and the checks below (and `tools/publish.py --dev`)
   only ask `coopmods.com`. List them with `grep -n 'root' "$CADDYFILE"`: only the `coopmods.com` block may name
   `/downloads/ffb-coop-site`, and none may name `/downloads` itself. Anything else is a stop for Martin before the
   first dev publish.
4. **Make the folder:** `mkdir -p /opt/downloads/ffb-coop-site/dev`.
5. **Check it**, from anywhere:
   - `curl -s -o /dev/null -w '%{http_code}\n' https://coopmods.com/dev/games.json` says `401`;
   - with the password, `curl -s -o /dev/null -w '%{http_code}\n' -K - https://coopmods.com/dev/games.json <<< "user = \"dev:$(cat ~/.config/coopmods/ffb-dev-password)\""`
     says `404` until the first dev publish, `200` after (`-K -` keeps the password off the command line);
   - the public paths are unchanged: `curl -s https://coopmods.com/games.json` still answers games.json without a
     password, and `https://coopmods.com/dev` (no slash) the placeholder.

`tools/publish.py --dev` refuses to upload anything until step 5's first check says 401, so a dev file can never go
up while the gate is missing. There is no per-person revoke: a password that leaked is replaced (above).

### Publishing to the dev channel

```
python tools/publish.py --dev --dry-run                       # check, write site/dev/, upload nothing
python tools/publish.py --dev                                 # the dev exe only
python tools/publish.py --dev --package mewgenics <folder> --package-version 77.0.1 --optional mewcoop_ui.swf
python tools/publish.py --dev --no-exe --package mewgenics <folder> --package-version 77.0.2 --optional mewcoop_ui.swf
python tools/publish.py --dev --no-exe                        # the games list only, when site/dev-games.json.in changed
```

- **The exe** is `build/Release/FFB Co-op - dev.exe`: `tools/vm_dev_build.sh` builds it (above, "Building the dev exe";
  a plain build does not make it) and `tools/authenticode.py sign --dev` signs it into that folder. An exe without our
  signature is refused, as in the public publish.
  Its version must be a dev version `N.0.D` (D at least 1): bump `FFB_DEV_BUILD` and `FFB_DEV_VERSION_STR` in
  `src/ffb_version.h` before each dev publish, or the live comparison refuses it ("bump the version"), exactly as
  for the public exe. `--release` is refused with `--dev`, and the public publish refuses a dev exe.
- **`--no-exe`** keeps the dev exe that is live -- its version, sha256 and size as the live dev games.json says
  them -- and uploads no exe. With `--package` it publishes a package; alone it publishes the games list, for a
  change to `site/dev-games.json.in`, and is refused when the list would be the live one again (#74).
- **A package** is one flat folder holding the package's files under their real names (for Mewgenics:
  `mewcoop_loader.exe`, `mewcoop.dll`, `mewcoop_ui.swf`). Every file goes in the manifest with its size and sha256,
  required unless named with `--optional`; the manifest is signed, and goes up after its files.
- **The games list** is `site/dev-games.json.in`; Mewgenics reads its dev manifest there. Publishing the exe alone
  is refused while a game's dev manifest is not live yet, so the first dev publish carries a package (or the game is
  pointed at its public manifest in that file). Every dev URL in it is under `https://ffbcoop.com/dev/`, where the
  dev exe sends the password; a list or a package manifest that would hold the text `coopmods.com` is refused, as
  the public games.json is (#74). Do not write `https://mewgenics.ffbcoop.com/dev/…` there: it redirects to the old
  name.
- Everything goes to `/opt/downloads/ffb-coop-site/dev/` and nowhere else; the temporary upload names are in that
  folder too. The signing key and the gates are the public publish's. It reads the live dev games.json over ssh, so
  publishing needs no password; set `FFB_DEV_PASSWORD` (e.g. `FFB_DEV_PASSWORD=$(cat ~/.config/coopmods/ffb-dev-password)`)
  to have it also read games.json back over https as the dev exe does.
