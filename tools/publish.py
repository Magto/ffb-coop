"""Publish FFB Co-op.exe and games.json to ffbcoop.com (SHIP_CMD, #7; ffbcoop.com since #35).

    python tools/publish.py [--release N] [--exe "build/Release/FFB Co-op.exe"] [--dry-run]

Release N is version "N.0.0" (docs/SPEC.md, "Versions"): v1 is 1.0.0, v2 is 2.0.0. Players and the site say
"vN"; games.json and the exe's version resource carry "N.0.0".

What it does, in order, and what makes it refuse:

1. Runs tools/doc_rules.sh and tools/scan_rules.sh; refuses on a non-zero exit, or when either is missing
   (a --dry-run only warns about a missing one).
2. Reads the exe: its sha256, its size and its version from the version resource (VS_FIXEDFILEINFO,
   FileVersion MAJOR.MINOR.PATCH). Refuses when there is no version resource, when FileVersion and
   ProductVersion disagree, when it is not a release version N.0.0, when --release N is given and the exe is
   not N.0.0 (set src/ffb_version.h and rebuild), or when --version is given and differs from the exe's.
   Checks its Authenticode signature (#71, tools/authenticode.py), on a --dry-run and for the dev exe too: refuses an exe
   that is not signed, was changed after signing, is not time-stamped or is not by the expected publisher, and says which.
3. Builds games.json: the `launcher` block from those bytes, the games list from site/games.json.in, and
   "signed_as": "games.json" (#23, docs/SPEC.md "Signatures": the file names itself inside the signed bytes), and
   checks the result against every docs/SPEC.md rule (a file the launcher would reject is never written).
   Signs it (#21, tools/signing.py): games.json.sig beside it, with the private key from COOPMODS_SIGNING_KEY or
   ~/.config/coopmods/signing.key. Refuses without that key, or with one whose public key is not in
   src/trusted_keys.h (the launcher would refuse what it signs). A --dry-run without the key only warns.
4. Compares with the games.json that is live now. Refuses a lower launcher version (installed launchers
   would never take it) and the same version with different bytes (installed launchers compare versions
   only, so they would never fetch the new bytes -- bump the version). Then reads every listed game's live
   manifest and its .sig, and refuses unless each is signed by a trusted key and says "signed_as":
   "<id> manifest" (#23): a launcher from #23 on refuses any other, so publishing it first would leave that
   game's players on their installed version. A --dry-run only warns.
   Then scans the exe with Microsoft Defender in the win11-build VM (#73, tools/defender_scan.py), the very bytes
   read in step 2 and with new definitions. Refuses, naming the detection, when Defender flags it, on a --dry-run too;
   refuses when the scan could not run, which a --dry-run only warns about. Refuses too when Windows there does not call
   the exe's signature valid and time-stamped (#71). The dev channel is not scanned.
5. Checks that ffbcoop.com routes /games.json.sig to the files (not the placeholder), so a launcher can
   fetch the signature. Uploads the exe under a temporary name, checks its sha256 on the server, moves it
   over launcher/FFB Co-op.exe; then games.json.sig and games.json the same way, games.json LAST, so it never
   advertises bytes that are not up yet. Then fetches all three over https WITHOUT a cookie and checks them,
   the signature against the trusted keys.

--dry-run does 1-4 (the live comparison only if the server answers) and writes site/games.json (and
site/games.json.sig when the key is there), and uploads nothing. The server layout and the Caddy block are in site/README.md.

The dev channel (#26, docs/SPEC.md "Dev channel") -- FFB Co-op - dev.exe and dev packages, for Martin and budda:

    python tools/publish.py --dev [--exe "build/Release/FFB Co-op - dev.exe" | --no-exe]
                                  [--package GAME_ID DIR --package-version V [--optional NAME ...]] [--dry-run]

Everything it writes on the server is under /opt/downloads/ffb-coop-site/dev/, served at ffbcoop.com/dev/ behind
the dev password; it never touches a public file (dev_put refuses any other path). The same gates, the same signing key,
the same version rules against the live dev games.json (read over ssh: publishing needs no password). The exe must be a
dev version MAJOR.0.D with D >= 1, which no release exe ever is; --release is refused with --dev. The games list is
site/dev-games.json.in. --no-exe keeps the dev exe that is live (its version, sha256 and size as the live dev
games.json says them) and uploads no exe: with --package it publishes a package, and alone the games list, when
site/dev-games.json.in has changed (#74; refused when the list would be the live one again).
--package writes a manifest for every file in DIR (all required except --optional ones),
signs it and uploads it to ffbcoop.com/dev/<GAME_ID>/; that game's manifest in dev-games.json.in must be that URL.
The dev games.json says "signed_as": "dev games.json", a dev manifest "<GAME_ID> manifest" (#23). Step 4's live-manifest
check runs on every listed manifest this publish does not write itself: a /dev/ one read with FFB_DEV_PASSWORD, and
without it only named in a warning.
Before uploading it checks that ffbcoop.com/dev/games.json answers 401 without a login, so nothing goes up while
the gate is not deployed; afterwards, that every published URL still does.

Every URL it writes is on ffbcoop.com (#35), in the dev games.json too (#74): its launcher and manifest URLs are under
ffbcoop.com/dev/, the only place a dev exe sends the dev password. No list it publishes names coopmods.com, the same
server under its old name: a launcher from #74 on does not know that name, fetches a URL exactly as written and sends
no dev password there, so a games.json or a dev manifest that would hold the text "coopmods.com" is refused. The server
keeps answering to the old name for launchers up to 1.0.0 and mod versions that read it, so after a dev publish the
no-login check still covers both names. A dev exe up to 2.0.1 sends the dev password to coopmods.com/dev/ only: it
still reads the dev games.json there, gets 401 on the launcher and on every manifest under ffbcoop.com/dev/, and no
longer updates itself (docs/SPEC.md, "Dev channel").
"""
import argparse, base64, hashlib, json, os, re, struct, subprocess, sys, tempfile, urllib.error, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import signing  # noqa: E402  -- tools/signing.py, #21
import defender_scan  # noqa: E402  -- tools/defender_scan.py, #73
import authenticode  # noqa: E402  -- tools/authenticode.py, #71

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = "root@89.167.37.21"
REMOTE = "/opt/downloads/ffb-coop-site"      # /downloads/ffb-coop-site in the caddy container
URL = "https://ffbcoop.com"
OLD_NAME = "coopmods.com"                    # the same server under its old name (#35): in no list we publish (#74)
OLD_URL = "https://" + OLD_NAME              # still answers, so the dev gate is checked there too
EXE_NAME = "FFB Co-op.exe"
LAUNCHER_URL = f"{URL}/launcher/FFB%20Co-op.exe"
GAMES_URL = f"{URL}/games.json"
SIG_URL = GAMES_URL + signing.SIG_SUFFIX
PLACEHOLDER = b"Mewgenics Coop -- coopmods.com"   # what the site block answers, on both names, for a path it does not route
DEFAULT_EXE = os.path.join(REPO, "build", "Release", EXE_NAME)
GAMES_IN = os.path.join(REPO, "site", "games.json.in")
GATES = ("tools/doc_rules.sh", "tools/scan_rules.sh")   # DOC_RULES_CMD, SCAN_RULES_CMD
GAMES_SIGNED_AS = signing.games_json_signed_as("public")   # "games.json" (#23)

# The dev channel (#26): one folder on the server, one URL prefix behind the shared dev password.
DEV_REMOTE = REMOTE + "/dev"
# The URLs written into the dev games.json are on ffbcoop.com (#74): a dev exe from 2.0.2 on sends the dev password
# to https://ffbcoop.com/dev/, and from #74 on to nothing else -- it fetches a URL exactly as written, so one on the
# server's old name answers it 401. A dev exe up to 2.0.1 sends the password to the old name only and stops updating.
DEV_URL = URL + "/dev"
DEV_EXE_NAME = "FFB Co-op - dev.exe"
DEV_LAUNCHER_URL = f"{DEV_URL}/launcher/FFB%20Co-op%20-%20dev.exe"
DEV_GAMES_URL = f"{DEV_URL}/games.json"            # what a dev exe from 2.0.2 on reads
DEV_SIG_URL = DEV_GAMES_URL + signing.SIG_SUFFIX
DEV_DEFAULT_EXE = os.path.join(REPO, "build", "Release", DEV_EXE_NAME)
DEV_GAMES_IN = os.path.join(REPO, "site", "dev-games.json.in")
DEV_GAMES_SIGNED_AS = signing.games_json_signed_as("dev")   # "dev games.json" (#23)
DEV_OUT_DIR = os.path.join(REPO, "site", "dev")
# The shared dev password, the same variable the dev exe's build reads (cmake/dev_password.cmake): optional here,
# lets the post-publish check read games.json back as the dev exe does, with the user name "dev".
DEV_PASSWORD_ENV = "FFB_DEV_PASSWORD"
DEV_LOGIN_USER = "dev"


class Refused(Exception):
    """A reason not to publish. main() prints it and exits 1."""


# ---- the exe ---------------------------------------------------------------------------------------

VS_FIXEDFILEINFO_SIG = struct.pack("<I", 0xFEEF04BD)


def exe_version(data):
    """-> "MAJOR.MINOR.PATCH" from the VS_FIXEDFILEINFO in a PE's version resource.

    Found by its signature rather than by walking the resource tree, which is enough for a file we built
    ourselves. The fourth (build) part is not part of the spec's version and is ignored."""
    i = data.find(VS_FIXEDFILEINFO_SIG)
    if i < 0 or i + 24 > len(data):
        raise Refused("the exe has no version resource (VS_FIXEDFILEINFO not found)")
    _sig, _struc, fms, fls, pms, pls = struct.unpack_from("<6I", data, i)
    fv = (fms >> 16, fms & 0xFFFF, fls >> 16)
    pv = (pms >> 16, pms & 0xFFFF, pls >> 16)
    if fv != pv:
        raise Refused("the exe's FileVersion %d.%d.%d and ProductVersion %d.%d.%d disagree" % (fv + pv))
    return "%d.%d.%d" % fv


def launcher_block(data, url=LAUNCHER_URL):
    return {"version": exe_version(data), "url": url,
            "sha256": hashlib.sha256(data).hexdigest(), "size": len(data)}


# ---- games.json: the rules of docs/SPEC.md, "Validation, field by field" -----------------------------

VERSION_RE = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)")
HEX64_RE = re.compile(r"[0-9a-fA-F]{64}")
ID_RE = re.compile(r"[a-z0-9-]{1,32}")
RESERVED = ({"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$"}
            | {f"{d}{i}" for d in ("COM", "LPT") for i in "123456789\u00b9\u00b2\u00b3"})   # ¹ ² ³


def version_key(v):
    return tuple(int(p) for p in v.split("."))


RELEASE_RE = re.compile(r"[1-9]\d*")


def release_version(n):
    """Release number N ("1", "2", ...) -> "N.0.0", the version games.json carries for vN (#24)."""
    if not isinstance(n, str) or not RELEASE_RE.fullmatch(n):
        raise Refused(f"release {n!r} is not a release number 1, 2, 3, ...")
    return f"{n}.0.0"


def is_release_version(v):
    """True for "N.0.0" with N >= 1: every published launcher is vN."""
    m = VERSION_RE.fullmatch(v)
    return bool(m) and m.group(1) != "0" and m.group(2) == "0" and m.group(3) == "0"


def is_dev_version(v):
    """True for "N.0.D" with N >= 1 and D >= 1: a dev build (src/ffb_version.h, FFB_DEV_BUILD). Never a release."""
    m = VERSION_RE.fullmatch(v)
    return bool(m) and m.group(1) != "0" and m.group(2) == "0" and m.group(3) != "0"


def plain_name_problem(name):
    """None if `name` is a plain file name (SPEC "Network file-name rule"), else why not."""
    if not isinstance(name, str) or not name:
        return "empty or not a string"
    if len(name) > 255:
        return "longer than 255 characters"
    if any(c in name for c in "/\\:"):
        return "contains / \\ or :"
    if any(ord(c) < 0x20 or ord(c) == 0x7F for c in name):
        return "contains a control character"
    if any(c in name for c in '<>"|?*'):
        return "contains a character Windows does not allow (< > \" | ? *)"
    if ".." in name or name == ".":
        return "is . or contains .."
    if name != name.strip(" ") or name.endswith("."):
        return "leading/trailing space or trailing ."
    # Windows drops trailing spaces from the part before the first dot: "nul .txt" is the device too.
    if name.split(".")[0].rstrip(" ").upper() in RESERVED:
        return "a Windows reserved device name"
    return None


def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def _https(v):
    return isinstance(v, str) and v.startswith("https://") and len(v) > len("https://")


def validate_games_json(doc):
    """-> list of problems; empty means the launcher would accept `doc`."""
    p = []
    if not isinstance(doc, dict):
        return ["top level is not an object"]
    if not _is_int(doc.get("schema")) or doc.get("schema") != 1:
        p.append("schema must be the integer 1")
    if "signed_as" in doc and not isinstance(doc["signed_as"], str):
        p.append("signed_as is not a string")
    la = doc.get("launcher")
    if not isinstance(la, dict):
        p.append("launcher missing or not an object")
    else:
        if not isinstance(la.get("version"), str) or not VERSION_RE.fullmatch(la["version"]):
            p.append("launcher.version is not MAJOR.MINOR.PATCH")
        if not _https(la.get("url")):
            p.append("launcher.url is not an absolute https:// URL")
        if not isinstance(la.get("sha256"), str) or not HEX64_RE.fullmatch(la["sha256"]):
            p.append("launcher.sha256 is not 64 hex digits")
        if not _is_int(la.get("size")) or la["size"] < 1:
            p.append("launcher.size is not an integer >= 1")
    games = doc.get("games")
    if not isinstance(games, list) or not games:
        p.append("games missing or empty")
        return p
    ids, exes = set(), set()
    for n, g in enumerate(games):
        w = f"games[{n}]"
        if not isinstance(g, dict):
            p.append(f"{w} is not an object"); continue
        gid = g.get("id")
        if not isinstance(gid, str) or not ID_RE.fullmatch(gid):
            p.append(f"{w}.id must be 1-32 of a-z 0-9 -")
        elif gid in ids:
            p.append(f"{w}.id {gid!r} is not unique")
        else:
            ids.add(gid)
        if not isinstance(g.get("name"), str) or not g["name"]:
            p.append(f"{w}.name is empty")
        for key in ("exe", "launcher"):
            v = g.get(key)
            why = plain_name_problem(v)
            if why:
                p.append(f"{w}.{key} {v!r}: {why}")
            elif not v.lower().endswith(".exe"):
                p.append(f"{w}.{key} {v!r} does not end in .exe")
        exe = g.get("exe")
        if isinstance(exe, str):
            if exe.lower() in exes:
                p.append(f"{w}.exe {exe!r} is not unique")
            exes.add(exe.lower())
        if not _is_int(g.get("steam_appid")) or g["steam_appid"] < 0:
            p.append(f"{w}.steam_appid is not an integer >= 0")
        if not _https(g.get("manifest")):
            p.append(f"{w}.manifest is not an absolute https:// URL")
    return p


def build_games_json(games_in, exe_bytes=None, launcher=None, signed_as=GAMES_SIGNED_AS):
    """-> the games.json document: what it is (`signed_as`, #23), the launcher block from `exe_bytes` (or `launcher`
    as given), the games from `games_in` (the parsed site/games.json.in). Refuses rather than return a file the
    launcher would reject."""
    if not isinstance(games_in, dict) or games_in.get("schema") != 1:
        raise Refused("site/games.json.in must be an object with \"schema\": 1")
    if "launcher" in games_in:
        raise Refused("site/games.json.in must not carry a launcher block -- it is written from the exe")
    if "signed_as" in games_in:
        raise Refused("site/games.json.in must not carry \"signed_as\" -- it is written by this script (#23)")
    doc = {"schema": 1, "signed_as": signed_as,
           "launcher": launcher if launcher is not None else launcher_block(exe_bytes),
           "games": games_in.get("games")}
    problems = validate_games_json(doc)
    if problems:
        raise Refused("games.json would be invalid:\n  " + "\n  ".join(problems))
    check_no_old_name(dumps(doc), "games.json")
    return doc


def check_no_old_name(text, what):
    """No list we publish names coopmods.com, the server's old name (#74). `text` is the file as it would go up.
    A launcher from #74 on fetches a URL exactly as written -- no ffbcoop.com form of it, no mirror, no dev
    password -- so the old name in a list is a download that stops working the day that name does, and a dev file
    behind it is one no dev exe can read."""
    if OLD_NAME in text.lower():
        raise Refused(f"{what} would name {OLD_NAME}, the server's old name, which no list we publish may (#74): "
                      f"write the URL on ffbcoop.com -- {URL}/dev/... on the dev channel")


def check_against_live(new, live):
    """Refuse what installed launchers would never pick up. `live` is the parsed live games.json or None."""
    if not isinstance(live, dict) or validate_games_json(live):
        return   # nothing (valid) there yet: any version is an update
    old, cur = live["launcher"], new["launcher"]
    if version_key(cur["version"]) < version_key(old["version"]):
        raise Refused(f"launcher {cur['version']} is older than the live {old['version']}")
    if cur["version"] == old["version"] and (cur["sha256"].lower() != old["sha256"].lower()
                                             or cur["size"] != old["size"]):
        raise Refused(f"launcher {cur['version']} is already live with different bytes -- installed "
                      "launchers compare versions only and would never fetch these; bump the version")


def under_dev(url):
    """On the dev channel: under https://ffbcoop.com/dev/, where a dev exe sends the dev password (#74)."""
    return isinstance(url, str) and url.startswith(DEV_URL + "/")


def check_no_dev_urls(doc):
    """The public games.json never points at the dev channel (#26): a public launcher has no login for it."""
    urls = [doc["launcher"]["url"]] + [g["manifest"] for g in doc["games"]]
    bad = [u for u in urls if under_dev(u)]
    if bad:
        raise Refused("the public games.json would point at the dev channel: " + ", ".join(bad))


def dumps(doc):
    return json.dumps(doc, indent=2) + "\n"


# ---- the dev channel's package manifest (#26) --------------------------------------------------------

def dev_manifest_url(game_id):
    return f"{DEV_URL}/{game_id}/manifest.json"


def build_package_manifest(game_id, folder, version, optional=()):
    """-> game `game_id`'s manifest of every file in `folder` (docs/SPEC.md, "The game manifest"): its name, size and
    sha256, required unless named in `optional`, and "signed_as": "<game_id> manifest" (#23). Refuses a folder the
    launcher could not install from."""
    if not isinstance(version, str) or not (VERSION_RE.fullmatch(version) or re.fullmatch(r"[0-9]+", version)):
        raise Refused(f"--package-version {version!r} is not N or X.Y.Z")
    if not os.path.isdir(folder):
        raise Refused(f"--package folder {folder} does not exist")
    names = sorted(os.listdir(folder))
    files, seen = [], set()
    for name in names:
        path = os.path.join(folder, name)
        if not os.path.isfile(path):
            raise Refused(f"{path} is not a file -- a package is one flat folder")
        if name == "manifest.json" or name.endswith(signing.SIG_SUFFIX):
            raise Refused(f"{path}: the manifest and its .sig are written by this script, not taken from the folder")
        why = plain_name_problem(name)
        if why:
            raise Refused(f"{path}: {why}")
        if name.lower() in seen:
            raise Refused(f"{path}: two files with this name in different case")
        seen.add(name.lower())
        with open(path, "rb") as f:
            data = f.read()
        if not data:
            raise Refused(f"{path} is empty")
        files.append({"name": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                      "required": name not in optional})
    if not files:
        raise Refused(f"--package folder {folder} is empty")
    missing = [o for o in optional if o not in [f["name"] for f in files]]
    if missing:
        raise Refused(f"--optional names a file that is not in {folder}: {', '.join(missing)}")
    manifest = {"signed_as": signing.manifest_signed_as(game_id), "version": version, "files": files}
    check_no_old_name(dumps(manifest), f"{game_id}'s manifest")
    return manifest


# ---- the network -----------------------------------------------------------------------------------

def run(cmd, check=True):
    print(">", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, text=True, capture_output=True)
    if check and r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        raise Refused(f"{cmd[0]} failed (exit {r.returncode})")
    return r


def fetch(url, timeout=20):
    """-> bytes, fetched with no cookie; None on a 404; raises on anything else."""
    req = urllib.request.Request(url, headers={"User-Agent": "ffb-coop-publish"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        raise


def fetch_live_games():
    data = fetch(f"{URL}/games.json")
    if data is None:
        return None
    try:
        return json.loads(data.decode("utf-8"))
    except ValueError:
        return None


def find_bash():
    """Git Bash on Windows: a bare `bash` there can be WSL's System32\\bash.exe, which runs in another tree."""
    if os.name == "nt":
        for p in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files (x86)\Git\bin\bash.exe"):
            if os.path.exists(p):
                return p
    return "bash"


def run_gates(dry_run):
    bash = find_bash()
    for gate in GATES:
        path = os.path.join(REPO, gate)
        if not os.path.exists(path):
            if dry_run:
                print(f"warning: {gate} is missing (it lands with #1); a real publish refuses")
                continue
            raise Refused(f"{gate} is missing")
        r = subprocess.run([bash, gate], cwd=REPO, text=True, capture_output=True)
        if r.returncode != 0:
            print(r.stdout[-3000:], r.stderr[-2000:])
            raise Refused(f"{gate} exited {r.returncode}")
        print(f"{gate}: ok")


def remote_put(local, remote_name, sha256, remote=REMOTE):
    """scp to a temporary name, check the sha256 there, then move into place (a rename, so a reader never
    sees half a file). `remote_name` is relative to `remote` and may contain a space."""
    tmp = f"{remote}/.upload-{sha256[:16]}"
    run(["scp", "-q", local, f"{HOST}:{tmp}"])
    r = run(["ssh", "-o", "ConnectTimeout=15", HOST, f"sha256sum {tmp}"])
    got = r.stdout.split()[0] if r.stdout.split() else ""
    if got.lower() != sha256.lower():
        run(["ssh", HOST, f"rm -f {tmp}"], check=False)
        raise Refused(f"{remote_name} arrived with sha256 {got or '?'}, expected {sha256}")
    run(["ssh", HOST, f"mv -f {tmp} '{remote}/{remote_name}'"])


def dev_put(local, remote_name, sha256):
    """remote_put into the dev folder, and nowhere else (#26): `remote_name` is one or two plain file names
    joined by "/", so neither the upload nor its temporary file can land outside /dev/."""
    parts = remote_name.split("/") if isinstance(remote_name, str) else []
    if not 1 <= len(parts) <= 2 or any(plain_name_problem(p) for p in parts):
        raise Refused(f"refusing to upload {remote_name!r}: not a plain path inside {DEV_REMOTE}")
    remote_put(local, remote_name, sha256, remote=DEV_REMOTE)


def verify_live(doc, keys):
    """Fetch all three over https with no cookie and check them against what was published; the signature
    must sign the live games.json bytes under one of `keys` (the launcher's)."""
    raw = fetch(GAMES_URL)
    try:
        live = None if raw is None else json.loads(raw.decode("utf-8"))
    except ValueError:   # not JSON at all, e.g. the placeholder page
        live = None
    if live != doc:
        raise Refused(f"{URL}/games.json does not answer the published file without a cookie")
    sig = fetch(SIG_URL)
    if sig is None or not signing.verify_bytes(raw, sig, keys):
        raise Refused(f"{SIG_URL} does not answer a valid signature of the live games.json without a cookie")
    exe = fetch(LAUNCHER_URL, timeout=120)
    la = doc["launcher"]
    if exe is None or len(exe) != la["size"] or hashlib.sha256(exe).hexdigest() != la["sha256"]:
        raise Refused(f"{LAUNCHER_URL} does not answer the published exe without a cookie")
    print(f"verified without a cookie: games.json, its signature and {EXE_NAME} {la['version']} "
          f"({la['size']} bytes)")


def check_sig_route():
    """Refuse before uploading anything when ffbcoop.com does not serve /games.json.sig from the files: the
    site block answers its placeholder for a path it does not route (site/README.md), and a launcher that
    cannot fetch the signature refuses games.json."""
    try:
        data = fetch(SIG_URL)
    except Exception as e:   # noqa: BLE001 -- any network failure
        raise Refused(f"cannot read {SIG_URL}: {e}")
    if data is not None and data.strip() == PLACEHOLDER:
        raise Refused(f"ffbcoop.com does not route {SIG_URL} to the files yet -- add /games.json.sig to the "
                      "site block's matcher first (site/README.md)")


def manifest_problem(game, data, sig, keys):
    """None when `data`, the bytes served at `game`'s manifest URL, is signed by one of `keys` (`sig` is the .sig
    beside it) and names itself as that game's manifest (#23); else why a launcher from #23 on would refuse it."""
    if data is None:
        return "is not there (HTTP 404)"
    signer = None if sig is None else signing.signer_of(data, sig, keys)
    if signer is None:
        return "has no valid signature by a trusted key beside it"
    try:
        m = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        return "is not JSON"
    want = signing.manifest_signed_as(game["id"])
    got = m.get("signed_as") if isinstance(m, dict) else None
    if got != want:
        return f"says \"signed_as\": {json.dumps(got)}, not {json.dumps(want)}"
    if not signing.may_sign(signer, want):
        return f"is signed by {signer}, a key that may not sign {json.dumps(want)} (src/trusted_keys.h)"
    return None


def check_manifest_names(doc, keys, dry_run, read=None):
    """Refuse before uploading anything when a game's live manifest is one a launcher from #23 on would refuse: not
    signed by a trusted key, or not saying "signed_as": "<id> manifest". Each game's own publish writes its manifest
    (Mewgenics': mewgenics-coop tools/publish_site.py), so it must carry the name before a launcher that checks it
    goes out (docs/SPEC.md, "Signatures"). A --dry-run only warns. `read(url)` -> the bytes, None on a 404, raises
    on anything else; default fetch (no login)."""
    read = read or fetch
    problems = []
    for g in doc["games"]:
        url = g["manifest"]
        try:
            why = manifest_problem(g, read(url), read(signing.signature_url(url)), keys)
        except Exception as e:   # noqa: BLE001 -- any network failure
            why = f"could not be read ({e})"
        if why:
            problems.append(f"{g['id']}: {url} {why}")
    if not problems:
        return
    msg = ("a launcher from #23 on would refuse these manifests, and their players would stay on the installed "
           "version -- publish each with \"signed_as\": \"<id> manifest\" first:\n  " + "\n  ".join(problems))
    if dry_run:
        print(f"warning: {msg}\n  a real publish refuses")
        return
    raise Refused(msg)


def check_dev_manifest_names(doc, keys, published, dry_run):
    """check_manifest_names for a dev publish (#23). A manifest published in this run is written with its name and is
    not read. Every other listed manifest is read live: a public one without a login, one under /dev/ with the dev
    password from FFB_DEV_PASSWORD. Without the password a /dev/ manifest cannot be read, so it is named in a warning
    and not checked."""
    password = os.environ.get(DEV_PASSWORD_ENV, "").strip()
    login = f"{DEV_LOGIN_USER}:{password}" if password else None
    games, unread = [], []
    for g in doc["games"]:
        if g["id"] in published:
            continue
        (unread if under_dev(g["manifest"]) and not login else games).append(g)
    if unread:
        print(f"warning: {DEV_PASSWORD_ENV} not set: not checked that these dev manifests say \"signed_as\" -- a dev "
              "exe from #23 on refuses them without it: " + ", ".join(g["manifest"] for g in unread))

    def read(url):
        code, body = http_status(url, login=login if under_dev(url) else None)
        if code == 404:
            return None
        if code != 200:
            raise Refused(f"HTTP {code}")
        return body

    if games:
        check_manifest_names({"games": games}, keys, dry_run, read=read)


def check_signed(exe_bytes, dev=False):
    """Refuse an exe that is not signed as ours, unchanged and time-stamped (#71): the very bytes to be published."""
    try:
        print("the exe is " + authenticode.describe(authenticode.check(exe_bytes)))
    except authenticode.Refused as e:
        raise Refused(f"{e}. Sign the built exe with tools/authenticode.py sign{' --dev' if dev else ''} "
                      "(site/README.md, \"Signing the exe\")")


def check_defender(exe_bytes, dry_run):
    """Refuse, before anything is signed or uploaded, an exe Defender flags or could not scan (#73)."""
    print("scanning the exe with Defender in the win11-build VM ...", flush=True)
    r = defender_scan.scan_bytes(exe_bytes, "publish")
    msg = defender_scan.describe(dict(r, what="the exe"))
    if r["verdict"] == defender_scan.CLEAN:
        print(msg)
        problem = defender_scan.signature_problem(r)
        if problem:
            raise Refused(f"{problem} (#71). Nothing was uploaded")
    elif dry_run and r["verdict"] == defender_scan.NOT_SCANNED:
        print(f"warning: {msg}; a real publish refuses")
    else:
        raise Refused(f"{msg}. Nothing was uploaded. Take it to Martin; add no Defender exclusion to get past it (#73)")


def signing_key(dry_run):
    """The private key, checked against src/trusted_keys.h. None on a --dry-run without one."""
    try:
        return signing.load_trusted_key(REPO)
    except signing.SigningError as e:
        if dry_run and not os.path.isfile(signing.key_path()):
            print(f"warning: {e}; games.json is not signed, and a real publish refuses")
            return None
        raise Refused(str(e))


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    """Never follow a redirect: urllib would send the Authorization header on to wherever it points. The 3xx comes
    back as the answer instead."""
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def http_status(url, login=None, timeout=20):
    """-> (HTTP status, body) for a GET of `url`, with HTTP Basic `login` ("user:password") when given; raises on
    a transport failure. With a login a redirect is never followed (as the dev exe, docs/SPEC.md "The dev
    password"): the 3xx is the status, so a read-back that wants 200 fails."""
    headers = {"User-Agent": "ffb-coop-publish"}
    opener = urllib.request.build_opener()
    if login:
        headers["Authorization"] = "Basic " + base64.b64encode(login.encode("utf-8")).decode("ascii")
        opener = urllib.request.build_opener(_NoRedirect)
    try:
        with opener.open(urllib.request.Request(url, headers=headers), timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        e.close()
        return e.code, b""


def check_dev_gate():
    """Refuse before uploading anything unless ffbcoop.com/dev/ answers 401 without a login: a dev file put up
    while the gate is not deployed would be public (site/README.md, "The dev channel")."""
    try:
        code, body = http_status(DEV_GAMES_URL)
    except Exception as e:   # noqa: BLE001 -- any network failure
        raise Refused(f"cannot read {DEV_GAMES_URL}: {e}")
    if code != 401:
        raise Refused(f"{DEV_GAMES_URL} answered HTTP {code} without a login, not 401 -- the dev gate is not up; "
                      "deploy the site block in site/README.md first")


def ssh_answer(cmd, what):
    """Runs `cmd` on the server. -> True on exit 0, False on exit 1 (the file is not there); raises Refused on
    anything else -- ssh itself fails with 255 -- so a dropped connection never reads as a missing file."""
    r = run(["ssh", "-o", "ConnectTimeout=15", HOST, cmd], check=False)
    if r.returncode in (0, 1):
        return r.returncode == 0, r
    raise Refused(f"could not {what} on the server (ssh exit {r.returncode})")


def ssh_read(path):
    """-> the text of a file on the server, or None when it is not there."""
    ok, r = ssh_answer(f"cat '{path}'", f"read {path}")
    return r.stdout if ok else None


def remote_exists(path):
    return ssh_answer(f"test -f '{path}'", f"look for {path}")[0]


def fetch_live_dev_games():
    """The live dev games.json, read over ssh (publishing needs no dev login). None when there is none."""
    text = ssh_read(f"{DEV_REMOTE}/games.json")
    if text is None:
        return None
    try:
        return json.loads(text)
    except ValueError:
        return None


def both_names(url):
    """-> `url` under ffbcoop.com and under coopmods.com, in that order: the server answers to both (#35), so a dev
    file must be behind the gate under both, though no list names the old one (#74)."""
    for a, b in ((URL + "/", OLD_URL + "/"), (OLD_URL + "/", URL + "/")):
        if url.startswith(a):
            rest = url[len(a):]
            return [URL + "/" + rest, OLD_URL + "/" + rest]
    return [url]


def verify_dev_live(urls, games_text):
    """After a dev publish: every published URL still answers 401 without a login on both names of the server
    (nothing went public), and, with FFB_DEV_PASSWORD set, games.json answers the published bytes with the dev
    credential at ffbcoop.com/dev/ -- the one place the password is sent, here as in the dev exe (#74)."""
    for url in [u for url in urls for u in both_names(url)]:
        code, _ = http_status(url)
        if code != 401:
            raise Refused(f"{url} answered HTTP {code} without a login -- the dev gate is not covering it")
    password = os.environ.get(DEV_PASSWORD_ENV, "").strip()
    if password:
        url = DEV_GAMES_URL
        code, body = http_status(url, login=f"{DEV_LOGIN_USER}:{password}")
        if code != 200 or body != games_text.encode("utf-8"):
            raise Refused(f"{url} with {DEV_PASSWORD_ENV} does not answer the published games.json (HTTP {code})")
        print(f"verified with the dev password: {url}")
    else:
        print(f"{DEV_PASSWORD_ENV} not set: the dev files were checked by sha256 on the server, not read back over https")


def sign_checked(path, key):
    """signing.sign_file, with a key that may not sign the file's name (#23) refused as a Refused."""
    try:
        return signing.sign_file(path, key)
    except signing.SigningError as e:
        raise Refused(str(e))


def write_signed(path, text, key, keys):
    """Writes `text` to `path` and, with a key, `path`.sig beside it, checked against `keys`. Never leaves a .sig
    of older bytes behind."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    sig = path + signing.SIG_SUFFIX
    if os.path.exists(sig):
        os.remove(sig)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    if key is not None:
        sign_checked(path, key)
        with open(path, "rb") as f, open(sig, "rb") as g:
            if not signing.verify_bytes(f.read(), g.read(), keys):
                raise Refused(f"{sig} does not verify against {signing.TRUSTED_KEYS_H}")
        print(f"signed {sig} with {signing.public_hex(key)}")
    return sig


def sha256_of(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def publish_dev(a):
    """The dev channel's publish (#26). See the module docstring."""
    if a.release is not None:
        raise Refused("--release is the public channel's; a dev build is published with --dev alone")
    if a.no_exe and a.exe_given:
        raise Refused("--exe and --no-exe together")
    packages = a.package or []
    if packages and not a.package_version:
        raise Refused("--package needs --package-version")
    if a.optional and not packages:
        raise Refused("--optional without --package")
    run_gates(a.dry_run)
    with open(a.games_in, encoding="utf-8") as f:
        games_in = json.load(f)

    try:
        live = fetch_live_dev_games()
    except Exception as e:   # noqa: BLE001 -- any ssh failure, Refused included
        if not a.dry_run:
            raise Refused(f"cannot read the live dev games.json on the server: {e}")
        print(f"warning: live dev games.json not read ({e}); skipped the live comparison")
        live = None

    exe = None
    if a.no_exe:
        if not isinstance(live, dict) or validate_games_json(live):
            raise Refused("--no-exe keeps the live dev launcher, and there is no valid live dev games.json")
        # The same file on the server, at the URL a dev exe sends the password to: a live list from before #74
        # names it under the server's old name, and this one must not.
        launcher = dict(live["launcher"], url=DEV_LAUNCHER_URL)
    else:
        if not os.path.exists(a.exe):
            raise Refused(f"missing: {a.exe} (build it with tools/vm_dev_build.sh, then sign it with "
                          "tools/authenticode.py sign --dev)")
        with open(a.exe, "rb") as f:
            exe = f.read()
        launcher = launcher_block(exe, DEV_LAUNCHER_URL)
        if not is_dev_version(launcher["version"]):
            raise Refused(f"the exe says {launcher['version']}, not a dev version MAJOR.0.D with D >= 1 -- build "
                          "FFB Co-op - dev.exe, and bump FFB_DEV_BUILD in src/ffb_version.h")
        if a.version and a.version != launcher["version"]:
            raise Refused(f"--version {a.version} but the exe says {launcher['version']}")
        check_signed(exe, dev=True)
    doc = build_games_json(games_in, launcher=launcher, signed_as=DEV_GAMES_SIGNED_AS)
    if not under_dev(doc["launcher"]["url"]):
        raise Refused(f"the dev launcher URL {doc['launcher']['url']} is not under {DEV_URL}/ -- a dev exe sends "
                      "the dev password nowhere else (#74)")
    check_against_live(doc, live)
    if a.no_exe and not packages and doc == live:
        raise Refused("--no-exe and no --package, and the live dev games.json already says exactly this: nothing to "
                      "publish")

    by_id = {g["id"]: g for g in doc["games"]}
    manifests = []   # (game id, folder, manifest doc)
    for game_id, folder in packages:
        game = by_id.get(game_id)
        if game is None:
            raise Refused(f"--package {game_id}: no such game in {os.path.relpath(a.games_in, REPO)}")
        if game["manifest"] != dev_manifest_url(game_id):
            raise Refused(f"--package {game_id}: its manifest in {os.path.relpath(a.games_in, REPO)} is "
                          f"{game['manifest']}, not {dev_manifest_url(game_id)}")
        m = build_package_manifest(game_id, folder, a.package_version, a.optional or ())
        # The launcher refuses a manifest that does not list the game's launcher as a required file
        # (docs/SPEC.md, games[].launcher), so such a package would never install.
        if not any(f["name"] == game["launcher"] and f["required"] for f in m["files"]):
            raise Refused(f"--package {game_id}: {folder} must hold {game['launcher']}, the game's launcher, and it "
                          "cannot be --optional")
        manifests.append((game_id, folder, m))
    published = {m[0] for m in manifests}
    for g in doc["games"]:
        if under_dev(g["manifest"]) and g["id"] not in published:
            if g["manifest"] != dev_manifest_url(g["id"]):
                raise Refused(f"{g['id']}: dev manifest {g['manifest']} is not {dev_manifest_url(g['id'])}")
            if a.dry_run:
                print(f"note: {g['id']} reads {g['manifest']}; a real publish refuses unless it is live")
            elif not remote_exists(f"{DEV_REMOTE}/{g['id']}/manifest.json"):
                raise Refused(f"{g['id']} reads {g['manifest']}, which is not published -- add "
                              f"--package {g['id']} <folder>, or point it at the public manifest")
    key = signing_key(a.dry_run)
    keys = signing.trusted_keys(REPO)
    check_dev_manifest_names(doc, keys, published, a.dry_run)

    out_dir = a.out or DEV_OUT_DIR
    games_text = dumps(doc)
    games_out = os.path.join(out_dir, "games.json")
    games_sig = write_signed(games_out, games_text, key, keys)
    written = []
    for game_id, folder, m in manifests:
        path = os.path.join(out_dir, game_id, "manifest.json")
        written.append((game_id, folder, m, path, write_signed(path, dumps(m), key, keys)))
        print(f"wrote {path}: {game_id} {m['version']}, {len(m['files'])} file(s)")
    print(f"wrote {games_out}: dev launcher {doc['launcher']['version']}, sha256 {doc['launcher']['sha256']}, "
          f"{len(doc['games'])} game(s)")
    if a.dry_run:
        print("dry run: nothing uploaded")
        return

    check_dev_gate()
    dirs = " ".join(f"'{DEV_REMOTE}/{d}'" for d in ["launcher"] + [w[0] for w in written])
    run(["ssh", "-o", "ConnectTimeout=15", HOST, f"mkdir -p {dirs}"])
    urls = [DEV_GAMES_URL, DEV_SIG_URL]
    if exe is not None:
        dev_put(a.exe, f"launcher/{DEV_EXE_NAME}", doc["launcher"]["sha256"])
        urls.append(DEV_LAUNCHER_URL)
    # Each package's files, then its .sig, then its manifest; games.json.sig and games.json LAST -- the same
    # order as the public publish, so no reader is sent to bytes that are not up yet.
    for game_id, folder, m, path, sig in written:
        for f in m["files"]:
            dev_put(os.path.join(folder, f["name"]), f"{game_id}/{f['name']}", f["sha256"])
        dev_put(sig, f"{game_id}/manifest.json{signing.SIG_SUFFIX}", sha256_of(sig))
        dev_put(path, f"{game_id}/manifest.json", sha256_of(path))
        urls.append(dev_manifest_url(game_id))
    dev_put(games_sig, f"games.json{signing.SIG_SUFFIX}", sha256_of(games_sig))
    dev_put(games_out, "games.json", sha256_of(games_out))
    verify_dev_live(urls, games_text)
    print("PUBLISHED (dev)", DEV_GAMES_URL)


# ---- main ------------------------------------------------------------------------------------------

def publish(a):
    run_gates(a.dry_run)
    if not os.path.exists(a.exe):
        raise Refused(f"missing: {a.exe} (build it with tools/vm_release_build.sh, then sign it with tools/authenticode.py sign)")
    with open(a.exe, "rb") as f:
        exe_bytes = f.read()
    with open(a.games_in, encoding="utf-8") as f:
        games_in = json.load(f)
    doc = build_games_json(games_in, exe_bytes)
    check_no_dev_urls(doc)
    ver = doc["launcher"]["version"]
    if a.release is not None and release_version(a.release) != ver:
        raise Refused(f"--release {a.release} is {release_version(a.release)} but the exe says {ver} -- "
                      f"set src/ffb_version.h to {release_version(a.release)} and rebuild")
    if not is_release_version(ver):
        raise Refused(f"the exe says {ver}, not a release version N.0.0 (v1 is 1.0.0) -- see docs/SPEC.md, Versions")
    if a.version and a.version != ver:
        raise Refused(f"--version {a.version} but the exe says {ver}")
    check_signed(exe_bytes)
    try:
        live = fetch_live_games()
    except Exception as e:   # noqa: BLE001 -- any network failure
        if not a.dry_run:
            raise Refused(f"cannot read the live {URL}/games.json: {e}")
        print(f"warning: live games.json not read ({e}); skipped the live comparison")
        live = None
    check_against_live(doc, live)
    key = signing_key(a.dry_run)
    keys = signing.trusted_keys(REPO)
    check_manifest_names(doc, keys, a.dry_run)
    check_defender(exe_bytes, a.dry_run)

    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    text = dumps(doc)
    sig_out = a.out + signing.SIG_SUFFIX
    if os.path.exists(sig_out):
        os.remove(sig_out)   # never leave a .sig of an older games.json beside the new one
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(f"wrote {a.out}: launcher {ver}, sha256 {doc['launcher']['sha256']}, "
          f"{doc['launcher']['size']} bytes, {len(doc['games'])} game(s)")
    if key is not None:
        sign_checked(a.out, key)
        with open(a.out, "rb") as f, open(sig_out, "rb") as g:
            if not signing.verify_bytes(f.read(), g.read(), keys):
                raise Refused(f"{sig_out} does not verify against {signing.TRUSTED_KEYS_H}")
        print(f"signed {sig_out} with {signing.public_hex(key)}")
    if a.dry_run:
        print("dry run: nothing uploaded")
        return

    check_sig_route()
    run(["ssh", "-o", "ConnectTimeout=15", HOST, f"mkdir -p {REMOTE}/launcher"])
    remote_put(a.exe, f"launcher/{EXE_NAME}", doc["launcher"]["sha256"])
    # The signature, then games.json LAST: a launcher reading mid-publish must never be sent to bytes that
    # are not up yet. Between the two moves a launcher sees the new .sig beside the old games.json, refuses
    # it and starts its installed version once -- the safe way round.
    with open(sig_out, "rb") as f:
        remote_put(sig_out, "games.json.sig", hashlib.sha256(f.read()).hexdigest())
    remote_put(a.out, "games.json", hashlib.sha256(text.encode("utf-8")).hexdigest())
    verify_live(doc, keys)
    print("PUBLISHED", f"{URL}/games.json")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--dev", action="store_true", help="publish to the dev channel, ffbcoop.com/dev/ (#26)")
    ap.add_argument("--exe", help="the built and signed launcher (default: build/Release/FFB Co-op.exe, or FFB Co-op - dev.exe "
                                  "with --dev)")
    ap.add_argument("--no-exe", action="store_true", help="--dev: keep the live dev launcher; publish a package, or alone "
                                                            "the changed games list")
    ap.add_argument("--package", nargs=2, action="append", metavar=("GAME_ID", "DIR"),
                    help="--dev: publish every file in DIR as GAME_ID's dev package")
    ap.add_argument("--package-version", help="--dev: the version the package's manifest shows (N or X.Y.Z)")
    ap.add_argument("--optional", action="append", metavar="NAME", help="--dev: a package file that is not required")
    ap.add_argument("--release", metavar="N", help="release N (v1, v2, ...): refuse unless the exe is N.0.0, "
                                                   "which is what games.json then carries")
    ap.add_argument("--version", help="refuse unless the exe's version resource says exactly this")
    ap.add_argument("--games-in", help="the games list source (default: site/games.json.in, or "
                                       "site/dev-games.json.in with --dev)")
    ap.add_argument("--out", help="where games.json is written (default: site/games.json); with --dev the folder "
                                  "games.json and the manifests are written to (default: site/dev)")
    ap.add_argument("--dry-run", action="store_true", help="check and write games.json; upload nothing")
    a = ap.parse_args(argv)
    a.exe_given = a.exe is not None
    if not a.dev:
        extra = [f for f, v in (("--no-exe", a.no_exe), ("--package", a.package),
                                ("--package-version", a.package_version), ("--optional", a.optional)) if v]
        if extra:
            print(f"REFUSED: {', '.join(extra)} only go with --dev", file=sys.stderr)
            return 1
    a.exe = a.exe or (DEV_DEFAULT_EXE if a.dev else DEFAULT_EXE)
    a.games_in = a.games_in or (DEV_GAMES_IN if a.dev else GAMES_IN)
    if not a.dev:
        a.out = a.out or os.path.join(REPO, "site", "games.json")
    try:
        publish_dev(a) if a.dev else publish(a)
    except Refused as e:
        print(f"REFUSED: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
