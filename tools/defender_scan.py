"""Scan the launcher with Microsoft Defender in the win11-build VM (#73).

    python tools/defender_scan.py FILE                 # scan a file here, e.g. build/Release/FFB Co-op.exe
    python tools/defender_scan.py --live [--if-due]    # scan the launcher that is published now, and keep the result
    python tools/defender_scan.py --status             # the last --live result; no scan

Exit 0: Defender found nothing. Exit 1: Defender flagged the file; the detection is named. Exit 2: not scanned, or
(--status) no scan today. The last line printed says the same in words. Only exit 0 is a pass: a scan that could not
run has shown nothing.

tools/publish.py calls scan_bytes with the bytes it is about to publish, before it signs or uploads anything.

Runs on magto-mini. The bytes go to the VM with sftp, inside a light vmbook booking (BUILD_HOST in
docs/agents/LEAD-CONFIG.md), and nothing goes to any other service. tools/defender_scan.ps1 is the half that runs there.
The clean answer needs all of: the file's sha256 in the VM is that of the bytes given, before and after the scan; the
definitions update exited 0; MpCmdRun exited 0 and said "found no threats", and did not say it skipped anything; and the
same command caught the EICAR test text beside it, so a scanner that would call any file clean is not believed.

The last line also says what Windows makes of the file's Authenticode signature (#71): whether it is valid, whose it is
and who time-stamped it. The exit code is the scan's alone; tools/publish.py asks signature_problem too.

--live fetches games.json and the launcher it names from ffbcoop.com as a player's launcher does, and keeps the result in
STATE_DIR: last.json, and one line per scan in log.jsonl. A detection stands, with exit 1, until a scan of that launcher is
clean or another one is published: a later scan that could not run does not hide it. --if-due scans only when the launcher
published now has no completed scan today (local time), else repeats today's result with its exit code, so it can be run
many times a day. Nothing here starts it: it is
run from a Ledung session, because a launchd job on magto-mini cannot read /Volumes/dev (site/README.md, "The daily scan").
"""
import argparse, base64, contextlib, datetime, hashlib, json, os, re, shlex, signal, subprocess, sys, tempfile, uuid

TOOLS = os.path.dirname(os.path.abspath(__file__))
PS1 = os.path.join(TOOLS, "defender_scan.ps1")
VM_TOOLS = os.environ.get("FFB_VM_TOOLS", "/Volumes/dev/projects/mini-vms/tools")   # as tools/vm_dev_build.sh
STATE_DIR = os.environ.get("FFB_SCAN_STATE", "/Volumes/dev/data/ffb-coop-launcher-scan")
EST_MIN = 5            # the booking's estimate: a VM start is not counted in it
MAX_WAIT_MIN = 60      # how long to stand in vmbook's line
RUN_MIN = 20           # then how long the VM's start and all tries may take
TRIES, TRY_S = 3, 150  # a scan takes about 10 s, 30 s more when the definitions update is tried again
SEND_S = 30            # sending the file, in each try: about 1 s

CLEAN, FLAGGED, NOT_SCANNED = "clean", "flagged", "not scanned"
EXIT = {CLEAN: 0, FLAGGED: 1, NOT_SCANNED: 2}


def result(verdict, detail, sha256="", definitions=""):
    """verdict: CLEAN, FLAGGED or NOT_SCANNED. detail: the detection names, or why there was no scan."""
    return {"verdict": verdict, "detail": detail, "sha256": sha256, "definitions": definitions}


def threat_names(text):
    return list(dict.fromkeys(n.strip() for n in re.findall(r"^\s*Threat\s*:\s*(\S.*)$", text, re.M)))


def detected(text):
    """True when this MpCmdRun output reports a threat."""
    return bool(threat_names(text) or re.search(r"found [1-9]\d* threat", text))


def scan_verdict(report, sha256):
    """The VM's report on the file with this sha256 -> a result. Anything short of a proven clean scan is NOT_SCANNED."""
    text = str(report.get("scan_text") or "")
    defs = str(report.get("definitions") or "")
    no = lambda why: result(NOT_SCANNED, why, sha256, defs)
    # A detection counts whatever else went wrong: old definitions or a file gone afterwards don't make it less of one.
    if report.get("sha_before") == sha256 and detected(text):
        return result(FLAGGED, ", ".join(threat_names(text)) or "a threat Defender did not name", sha256, defs)
    if report.get("error"):
        return no(f"the scan failed in the VM: {report['error']}")
    if report.get("sha_before") != sha256 or report.get("sha_after") != sha256:
        return no("the file in the VM was not the file to scan, before or after the scan")
    if report.get("update_exit") != 0:
        return no(f"Defender's definitions could not be updated (exit {report.get('update_exit')})")
    if report.get("scan_exit") != 0 or "found no threats" not in text or "skipped" in text:
        return no(f"MpCmdRun exit {report.get('scan_exit')}, without a clean answer: {' / '.join(text.split(chr(10))[-4:])}")
    if not detected(str(report.get("control_text") or "")):
        return no(f"Defender did not report the EICAR test text either (exit {report.get('control_exit')}), so its "
                  "clean answer shows nothing")
    return result(CLEAN, "found no threats", sha256, defs)


def vm_command(who):
    """The command that books the VM and scans there (booked, below); the file goes on its standard input."""
    return [os.path.join(VM_TOOLS, "vmbook"), "run", "--light", "--est", str(EST_MIN), "--max-wait", str(MAX_WAIT_MIN),
            "--who", f"FFB Co-op/{who}", "--what", "launcher Defender scan", "--",
            sys.executable, os.path.abspath(__file__), "--booked"]


def booked(data64):
    """Inside the booking: copies the file (given as base64) to the VM, runs defender_scan.ps1 on it there and prints its
    report. -> 0, or 1 without a report. A try has a time limit, and one that brought no report is made again. A report
    is never asked for twice, whatever it says."""
    with open(PS1, encoding="utf-8") as f:
        script = f.read()
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "launcher")
        with open(path, "wb") as f:
            f.write(base64.b64decode(data64))
        for n in range(1, TRIES + 1):
            try:
                out = one_try(path, script)
            except subprocess.TimeoutExpired:
                out = ""
            if "FFBSCAN " in out:
                print(out, flush=True)
                return 0
            print(f"defender_scan: try {n} of {TRIES} brought no report from the VM", file=sys.stderr, flush=True)
    return 1


def one_try(path, script):
    """-> what the scan in the VM printed; "" when the file could not be sent. Raises subprocess.TimeoutExpired.
    The file goes with sftp and nothing goes on the script's standard input: of 100 launcher-sized files sent there 11
    hung, 8 of them halfway through the file, and of 200 sent with sftp none did (#86, 2026-12-28)."""
    folder = "C:/src/ffb-coop-scan-" + uuid.uuid4().hex   # a new one each try: one that was cut off may still be at work
    if not send(path, folder):
        print("defender_scan: the file could not be sent to the VM", file=sys.stderr, flush=True)
        return ""
    script = script.replace("@DIR@", folder.replace("/", "\\"))
    cmd = [os.path.join(VM_TOOLS, "win11-ssh"), "powershell -NoProfile -NonInteractive -EncodedCommand "
           + base64.b64encode(script.encode("utf-16-le")).decode("ascii")]
    return subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True, encoding="utf-8",
                          errors="replace", timeout=TRY_S).stdout


def send(path, folder):
    """Copies the file at path into a new folder in the VM. -> True when all of it went, within SEND_S."""
    ssh = shlex.quote(os.path.join(VM_TOOLS, "win11-ssh"))
    p = subprocess.Popen(["sftp", "-q", "-b", "-", "-D", ssh + " -s sftp"], stdin=subprocess.PIPE,
                         stdout=subprocess.DEVNULL, text=True, start_new_session=True)
    try:
        p.communicate(f'mkdir "/{folder}"\nput "{path}" "/{folder}/FFB Co-op.exe"\n', timeout=SEND_S)
    except BaseException as e:
        with contextlib.suppress(ProcessLookupError, PermissionError):   # it ended just now
            os.killpg(p.pid, signal.SIGKILL)   # sftp and the ssh it started, which would live on by itself
        p.wait()
        if not isinstance(e, subprocess.TimeoutExpired):
            raise
    return p.returncode == 0


def run_in_vm(data, who):
    """-> (exit code, stdout) of the booked scan. Raises OSError or subprocess.TimeoutExpired."""
    p = subprocess.Popen(vm_command(who), stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                         encoding="utf-8", errors="replace")
    try:
        out, _ = p.communicate(base64.b64encode(data).decode("ascii"), timeout=(MAX_WAIT_MIN + RUN_MIN) * 60)
    except BaseException:
        p.send_signal(signal.SIGTERM)   # vmbook gives the booking back on SIGTERM; on SIGKILL it could not
        p.wait()
        raise
    return p.returncode, out


def scan_bytes(data, who="defender-scan"):
    """Scan exactly these bytes -> a result. Never raises for a scan that could not run: that is NOT_SCANNED."""
    sha256 = hashlib.sha256(data).hexdigest()
    try:
        rc, out = run_in_vm(data, who)
    except Exception as e:   # noqa: BLE001 -- whatever went wrong, the file is not scanned
        return result(NOT_SCANNED, f"the scan could not be started or did not finish: {type(e).__name__}", sha256)
    lines = [l for l in out.splitlines() if l.startswith("FFBSCAN ")]
    if rc != 0 or len(lines) != 1:
        return result(NOT_SCANNED, f"no report from the VM (exit {rc}; 70 and 71 are vmbook's: no turn, no VM)", sha256)
    try:
        report = json.loads(lines[0][len("FFBSCAN "):])
    except ValueError:
        return result(NOT_SCANNED, "the VM's report could not be read", sha256)
    return dict(scan_verdict(report, sha256), signature=report.get("signature"))


def signature_problem(r):
    """None when Windows called the file's signature valid and time-stamped (#71), else why not."""
    s = r.get("signature")
    if not isinstance(s, dict):
        return "the VM did not say whether the signature is valid"
    if s.get("status") != "Valid":
        return f"Windows says the signature is not valid: {s.get('status')}, {s.get('message')}"
    if not s.get("stamper"):
        return "Windows finds no time stamp on the signature"
    if s.get("signtool_exit") not in (None, 0):   # None: there is no signtool in the VM
        return f"signtool verify exit {s['signtool_exit']}: {' / '.join(str(s.get('signtool_text')).split(chr(10))[-4:])}"
    return None


def describe(r):
    defs = f" (definitions {r['definitions']})" if r["definitions"] else ""
    say = {CLEAN: "Defender found no threats in", FLAGGED: f"DEFENDER FLAGS THIS FILE as {r['detail']}:",
           NOT_SCANNED: f"NOT SCANNED, {r['detail']}:"}[r["verdict"]]
    windows = ""
    if r.get("signature"):
        s = r["signature"]
        windows = "; " + (signature_problem(r) or f"Windows says the signature is valid, by {s.get('publisher')}, "
                                                  f"time-stamped by {s['stamper']}")
    return f"{say} {r.get('what', 'the file')}, sha256 {r['sha256'] or 'unknown'}{defs}{windows}"


# ---- the published launcher, once a day ------------------------------------------------------------

def fetch_live():
    """-> (version, bytes) of the launcher the live games.json names. Raises when it is not there or not that file."""
    import publish   # here, not at the top: publish imports this module
    doc = publish.fetch_live_games()
    if not isinstance(doc, dict) or publish.validate_games_json(doc):
        raise ValueError("the live games.json is missing or not valid")
    la = doc["launcher"]
    data = publish.fetch(la["url"], timeout=120)
    if data is None or hashlib.sha256(data).hexdigest() != la["sha256"].lower():
        raise ValueError(f"{la['url']} is not the file the live games.json names")
    return la["version"], data


def scan_live(now):
    try:
        version, data = fetch_live()
    except Exception as e:   # noqa: BLE001 -- any network failure: reported as not scanned, never as clean
        r = result(NOT_SCANNED, f"the published launcher could not be fetched: {e}")
        r["what"] = "the published launcher"
    else:
        r = scan_bytes(data, "daily-scan")
        r["what"] = f"the published launcher {version}"
    r["at"] = now.isoformat(timespec="seconds")
    before = last_live()
    if r["verdict"] == NOT_SCANNED and before and r["sha256"] in ("", before["sha256"]):
        stands = before["at"] + ": " + describe(before) if before["verdict"] == FLAGGED else before.get("stands")
        if stands:
            r["stands"] = stands
            r["sha256"] = before["sha256"]
    os.makedirs(STATE_DIR, exist_ok=True)
    with open(os.path.join(STATE_DIR, "log.jsonl"), "a", encoding="utf-8") as f:
        f.write(json.dumps(r) + "\n")
    tmp = os.path.join(STATE_DIR, "last.json.new")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(r, f, indent=2)
    os.replace(tmp, os.path.join(STATE_DIR, "last.json"))
    return r


def last_live():
    """The last --live result, or None when there is none that can be read."""
    try:
        with open(os.path.join(STATE_DIR, "last.json"), encoding="utf-8") as f:
            r = json.load(f)
        return r if r["verdict"] in EXIT and r["at"] and describe(r) else None
    except (OSError, ValueError, KeyError, TypeError):
        return None


def live_sha256():
    """The sha256 the live games.json names, or None when it cannot be read."""
    import publish
    try:
        return publish.fetch_live_games()["launcher"]["sha256"].lower()
    except Exception:   # noqa: BLE001 -- then today's result is repeated as it is
        return None


def done_today(r, now):
    """True when `r` is a scan that completed today. One that could not run is tried again."""
    return r is not None and r["verdict"] != NOT_SCANNED and r["at"][:10] == now.date().isoformat()


def main(argv=None):
    """run, with a crash as exit 2: Python's own exit code for one is 1, which here means a detection."""
    try:
        return run(argv)
    except Exception as e:   # noqa: BLE001
        print(f"NOT SCANNED: {type(e).__name__}: {e}")
        return EXIT[NOT_SCANNED]


def run(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("file", nargs="?", help="the file to scan")
    what.add_argument("--live", action="store_true", help="scan the published launcher and keep the result")
    what.add_argument("--booked", action="store_true", help=argparse.SUPPRESS)   # internal: inside the vmbook booking
    what.add_argument("--status", action="store_true", help="print the last --live result; exit 2 without a scan today")
    ap.add_argument("--if-due", action="store_true", help="--live: only when no scan has completed today")
    a = ap.parse_args(argv)
    if a.if_due and not a.live:
        ap.error("--if-due only goes with --live")
    if a.booked:
        # vmbook passes these on: leave through the clean-up, so no copy of the file and no ssh stays.
        for s in (signal.SIGTERM, signal.SIGHUP):
            signal.signal(s, lambda n, _: sys.exit(128 + n))
        return booked(sys.stdin.read())
    now = datetime.datetime.now().astimezone()
    if a.file:
        with open(a.file, "rb") as f:
            r = scan_bytes(f.read())
        r["what"] = a.file
    elif a.live:
        r = last_live() if a.if_due else None
        if not done_today(r, now) or live_sha256() not in (None, r["sha256"]):
            r = scan_live(now)
    else:
        r = last_live()
        if r is None:
            print(f"NOT SCANNED: no result in {STATE_DIR}")
            return EXIT[NOT_SCANNED]
    print((f"{r['at']}: " if "at" in r else "") + describe(r))
    if r.get("stands"):
        print(f"AN EARLIER DETECTION STANDS, {r['stands']}")
        return EXIT[FLAGGED]
    if a.status and r["verdict"] == CLEAN and not done_today(r, now):
        print("NOT SCANNED today: the result above is an older one")
        return EXIT[NOT_SCANNED]
    return EXIT[r["verdict"]]


if __name__ == "__main__":
    sys.exit(main())
