"""Unit tests for tools/defender_scan.py (#73): what counts as a clean scan, and the daily scan of the published
launcher. No network and no VM: MpCmdRun's answers are what it printed in win11-build on 2026-12-28.

    python -m unittest discover -s tests -p "test_*.py"
"""
import base64, contextlib, datetime, hashlib, io, json, os, re, signal, stat, sys, tempfile, time, unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
import defender_scan as ds  # noqa: E402
import publish  # noqa: E402

DATA = b"MZ the launcher"
SHA = hashlib.sha256(DATA).hexdigest()
NO_THREATS = "Scan starting...\nScan finished.\nScanning C:\\src\\x\\FFB Co-op.exe found no threats."
SKIPPED = "Scan starting...\nScan finished.\nScanning C:\\src\\x\\FFB Co-op.exe was skipped."
NO_FILE = "Scan starting...\nCmdTool: Failed with hr = 0x80508023."


def threat(name):
    return ("Scan starting...\nScan finished.\nScanning C:\\src\\x\\FFB Co-op.exe found 1 threats.\n\n"
            "<===========================LIST OF DETECTED THREATS==========================>\n"
            "----------------------------- Threat information ------------------------------\n"
            f"Threat                  : {name}\nResources               : 1 total\n"
            "    file                : C:\\src\\x\\FFB Co-op.exe\n")


def report(**change):
    return dict({"error": "", "sha_before": SHA, "sha_after": SHA, "update_exit": 0, "update_text": "",
                 "scan_exit": 0, "scan_text": NO_THREATS, "definitions": "1.469.10.0",
                 "control_exit": 2, "control_text": threat("Virus:DOS/EICAR_Test_File")}, **change)


def answer(rep, rc=0):
    return rc, "FFBSCAN " + json.dumps(rep) + "\nRELEASED 1 exit=0\n"


class Verdict(unittest.TestCase):
    def test_clean(self):
        r = ds.scan_verdict(report(), SHA)
        self.assertEqual((r["verdict"], r["sha256"], r["definitions"]), (ds.CLEAN, SHA, "1.469.10.0"))

    def test_flagged_names_the_detection(self):
        for change in ({}, {"update_exit": 2}, {"sha_after": ""}, {"error": "x"}):   # still a detection
            with self.subTest(change=change):
                r = ds.scan_verdict(report(scan_exit=2, scan_text=threat("Trojan:Win32/Yomal!rfn"), **change), SHA)
                self.assertEqual((r["verdict"], r["detail"]), (ds.FLAGGED, "Trojan:Win32/Yomal!rfn"))

    def test_flagged_without_a_name_is_still_flagged(self):
        r = ds.scan_verdict(report(scan_exit=2, scan_text="Scanning x found 2 threats."), SHA)
        self.assertEqual(r["verdict"], ds.FLAGGED)

    def test_anything_short_of_a_proven_clean_scan_is_not_one(self):
        self.assertEqual(ds.scan_verdict(report(), SHA)["verdict"], ds.CLEAN)
        for change in ({"scan_text": SKIPPED},                        # exit 0: an excluded folder, no -DisableRemediation
                       {"scan_text": NO_THREATS + "\n" + SKIPPED},
                       {"scan_exit": 2, "scan_text": NO_FILE},        # a wrong path: exit 2, as a detection has
                       {"scan_exit": 2}, {"scan_text": ""}, {"scan_exit": None, "scan_text": None},
                       {"update_exit": 2}, {"update_exit": None},
                       {"sha_before": "0" * 64}, {"sha_after": "0" * 64}, {"sha_after": ""},
                       {"error": "Access is denied"},
                       {"control_exit": 0, "control_text": NO_THREATS}, {"control_text": None}):
            with self.subTest(change=change):
                r = ds.scan_verdict(report(**change), SHA)
                self.assertEqual(r["verdict"], ds.NOT_SCANNED)
                self.assertTrue(r["detail"])
        self.assertEqual(ds.scan_verdict({}, SHA)["verdict"], ds.NOT_SCANNED)


class WindowsSignature(unittest.TestCase):
    """What Windows says of the file's Authenticode signature (#71), beside the scan and never instead of it."""
    VALID = {"status": "Valid", "message": "Signature verified.", "publisher": "CN=Us", "stamper": "CN=Microsoft",
             "signtool_exit": 0, "signtool_text": "Successfully verified"}

    def scan(self, signature):
        with mock.patch.object(ds, "run_in_vm", return_value=answer(report(signature=signature))):
            return ds.scan_bytes(DATA)

    def test_valid(self):
        for change in ({}, {"signtool_exit": None, "signtool_text": ""}):   # a VM with no signtool
            r = self.scan(dict(self.VALID, **change))
            self.assertEqual((r["verdict"], ds.signature_problem(r)), (ds.CLEAN, None))
            self.assertIn("valid, by CN=Us, time-stamped by CN=Microsoft", ds.describe(r))

    def test_not_valid_is_said_and_the_scan_still_counts(self):
        for signature, why in ((dict(self.VALID, status="NotSigned", message="no signature"), "NotSigned, no signature"),
                               (dict(self.VALID, stamper=""), "no time stamp"),
                               (dict(self.VALID, signtool_exit=2, signtool_text="a\nnot time stamped"), "exit 2: a / not time"),
                               ({"status": "not checked", "message": "x"}, "not checked, x")):
            with self.subTest(why=why):
                r = self.scan(signature)
                self.assertEqual(r["verdict"], ds.CLEAN)
                self.assertIn(why, ds.signature_problem(r))
                self.assertIn(why, ds.describe(r))

    def test_no_word_is_not_valid(self):
        self.assertTrue(ds.signature_problem(self.scan(None)))
        self.assertTrue(ds.signature_problem({"verdict": ds.NOT_SCANNED}))


class ScanBytes(unittest.TestCase):
    def scan(self, **kw):
        with mock.patch.object(ds, "run_in_vm", **kw):
            return ds.scan_bytes(DATA)

    def test_the_vms_report_is_judged(self):
        self.assertEqual(self.scan(return_value=answer(report()))["verdict"], ds.CLEAN)
        r = self.scan(return_value=answer(report(scan_exit=2, scan_text=threat("Trojan:Win32/Yomal!rfn"))))
        self.assertEqual((r["verdict"], r["detail"]), (ds.FLAGGED, "Trojan:Win32/Yomal!rfn"))

    def test_no_report_is_not_scanned(self):
        for kw in ({"side_effect": FileNotFoundError("vmbook")},
                   {"side_effect": ds.subprocess.TimeoutExpired("vmbook", 1)},
                   {"side_effect": ValueError("bad bytes")},
                   {"return_value": (70, "GAVEUP\n")}, {"return_value": (71, "VMFAIL 1\n")},
                   {"return_value": (0, "")}, {"return_value": (0, "FFBSCAN {half\n")},
                   {"return_value": answer(report(), rc=1)}):
            with self.subTest(kw=kw):
                r = self.scan(**kw)
                self.assertEqual((r["verdict"], r["sha256"]), (ds.NOT_SCANNED, SHA))

    @unittest.skipIf(os.name == "nt", "the scan is started from magto-mini; the stand-ins are shell scripts")
    def test_the_bytes_and_the_vm_script_reach_the_vm_and_a_lost_try_is_made_again(self):
        # vmbook runs what follows its "--"; sftp keeps the file it is to send, in the name of the folder it goes to;
        # win11-ssh keeps the command it gets and what is on its input, and answers from the file for its try, if any.
        # A try that hangs says "flagged" if it is left alone, so only one that was cut off can end clean.
        for tries, want in ((["", "good"], ds.CLEAN), (["hang", "good"], ds.CLEAN), (["bad", "good"], ds.FLAGGED),
                            (["nosend", "good"], ds.CLEAN), (["hangsend", "good"], ds.CLEAN),
                            (["", "", "", "good"], ds.NOT_SCANNED)):
            with self.subTest(tries=tries), tempfile.TemporaryDirectory() as tmp:
                def write(name, text):
                    path = os.path.join(tmp, name)
                    with open(path, "w") as f:
                        f.write(text)
                    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
                write("good", answer(report())[1])
                write("bad", answer(report(scan_exit=2, scan_text=threat("Trojan:Win32/Yomal!rfn")))[1])
                write("hang", "")
                for n, name in enumerate(tries, 1):
                    write(f"try{n}", name)
                write("n", "0")
                write("vmbook", '#!/bin/sh\necho "$2" > "$FFB_VM_TOOLS/kind"\n'
                                'while [ "$1" != -- ]; do shift; done; shift; exec "$@"\n')
                write("sftp", '#!/bin/sh\ncd "$FFB_VM_TOOLS"; n=$(($(cat n) + 1)); echo $n > n; t=$(cat try$n)\n'
                              'printf "%s" "$*" > sftp_args; cat > batch; cat batch >> batches\n'
                              '[ "$t" = nosend ] && exit 1\n'
                              '[ "$t" = hangsend ] && { sh -c "sleep 4; echo > outlived"; exit 0; }\n'
                              'cp "$(sed -n \'s/^put "\\([^"]*\\)" .*/\\1/p\' batch)" sent\n')
                write("win11-ssh", '#!/bin/sh\ncd "$FFB_VM_TOOLS"; n=$(cat n); echo $n >> scans\n'
                                   'printf "%s" "$1" > cmd; cat > stdin; t=$(cat try$n)\n'
                                   '[ "$t" = hang ] && sleep 8 && t=bad\n[ -n "$t" ] && cat "$t"; exit 0\n')
                # The time limit of a try is read in a child process, so a copy of the tool with a short one runs.
                for name in ("defender_scan.py", "defender_scan.ps1"):
                    with open(os.path.join(os.path.dirname(ds.PS1), name), encoding="utf-8") as f:
                        write(name, f.read().replace("TRIES, TRY_S = 3, 150", "TRIES, TRY_S = 3, 2")
                              .replace("SEND_S = 30", "SEND_S = 2"))
                path = tmp + os.pathsep + os.environ["PATH"]
                with mock.patch.dict(os.environ, {"FFB_VM_TOOLS": tmp, "PATH": path}), mock.patch.object(ds, "VM_TOOLS", tmp), \
                        mock.patch.object(ds, "__file__", os.path.join(tmp, "defender_scan.py")):
                    self.assertEqual(ds.scan_bytes(DATA)["verdict"], want)

                def read(name):
                    with open(os.path.join(tmp, name)) as f:
                        return f.read()
                self.assertEqual(int(read("n")), {ds.CLEAN: 2, ds.FLAGGED: 1, ds.NOT_SCANNED: 3}[want])
                self.assertEqual(read("sent").encode("ascii"), DATA)
                self.assertEqual(read("stdin"), "")   # what is sent there may never arrive whole (#86)
                self.assertEqual(read("scans").split(), [str(n) for n, t in enumerate(tries[:int(read("n"))], 1)
                                                         if "send" not in t])
                self.assertEqual(read("sftp_args"), f"-q -b - -D {os.path.join(tmp, 'win11-ssh')} -s sftp")
                folders = re.findall('^mkdir "/(C:/src/ffb-coop-scan-[0-9a-f]{32})"$', read("batches"), re.M)
                self.assertEqual(len(set(folders)), int(read("n")))   # a new one each try: mkdir fails on an old one
                folder = folders[-1]
                self.assertIn(f'" "/{folder}/FFB Co-op.exe"', read("batch"))
                self.assertEqual(read("kind").strip(), "--light")
                script = base64.b64decode(read("cmd").split(" ")[-1]).decode("utf-16-le")
                self.assertIn("$dir = '" + folder.replace("/", "\\") + "'\n", script)   # it scans where the file went
                self.assertIn("$file = Join-Path $dir 'FFB Co-op.exe'\n", script)
                if "hangsend" in tries:   # what sftp started ends with it
                    time.sleep(3)
                    self.assertFalse(os.path.exists(os.path.join(tmp, "outlived")))
                code = [l for l in script.splitlines() if not l.lstrip().startswith("#")]   # comments name the flag too
                scans = [l for l in code if "'-Scan'" in l]
                self.assertEqual(len(scans), 2)   # the file and the control
                for l in scans:
                    self.assertIn("'-DisableRemediation'", l)
                self.assertTrue([l for l in code if "'-SignatureUpdate'" in l])


@unittest.skipIf(os.name == "nt", "the scan is started from magto-mini; the stand-in is a shell script")
class Stopped(unittest.TestCase):
    def test_a_stopped_booking_leaves_no_copy_of_the_file_and_no_sftp(self):
        for stop in (signal.SIGTERM, signal.SIGHUP):
            with self.subTest(stop=stop), tempfile.TemporaryDirectory() as tmp:
                os.mkdir(os.path.join(tmp, "t"))
                sftp = os.path.join(tmp, "sftp")
                with open(sftp, "w") as f:
                    f.write('#!/bin/sh\ncd "$FFB_VM_TOOLS"; { echo $$; ls "$TMPDIR"/*/; } > seen.new; mv seen.new seen\n'
                            'exec sleep 20\n')
                os.chmod(sftp, 0o755)
                env = dict(os.environ, FFB_VM_TOOLS=tmp, TMPDIR=os.path.join(tmp, "t"),
                           PATH=tmp + os.pathsep + os.environ["PATH"])
                p = ds.subprocess.Popen([sys.executable, ds.__file__, "--booked"], stdin=ds.subprocess.PIPE, env=env)
                p.stdin.write(base64.b64encode(DATA))
                p.stdin.close()
                seen, end = os.path.join(tmp, "seen"), time.monotonic() + 15
                while not os.path.exists(seen) and time.monotonic() < end:
                    time.sleep(0.05)
                with open(seen) as f:
                    pid, *names = f.read().split()
                self.assertIn("launcher", names)   # the copy and sftp were there when the stop came
                os.kill(int(pid), 0)
                p.send_signal(stop)
                self.assertEqual(p.wait(10), 128 + stop)
                self.assertEqual(os.listdir(os.path.join(tmp, "t")), [])
                with self.assertRaises(ProcessLookupError):
                    os.kill(int(pid), 0)


class VmScripts(unittest.TestCase):
    def test_no_script_reads_to_the_end_of_its_input_and_the_scan_reads_none(self):
        # Windows' sshd does not always pass on the end, nor all of a big file, and the script waits for ever (#86).
        to_the_end = re.compile(r"Console\]::(In\.ReadToEnd|OpenStandardInput)|\$input\b", re.I)
        self.assertTrue(to_the_end.search("$bytes = [Convert]::FromBase64String([Console]::In.ReadToEnd())"))
        scripts = {}
        for name in os.listdir(os.path.dirname(ds.PS1)):
            if name.endswith(".ps1"):
                with open(os.path.join(os.path.dirname(ds.PS1), name), encoding="utf-8") as f:
                    scripts[name] = f.read()
        self.assertIn("Console]::In", scripts["vm_dev_build.ps1"])   # one line, the dev password
        self.assertNotIn("Console]::In", scripts["defender_scan.ps1"])
        self.assertEqual([n for n, text in scripts.items() if to_the_end.search(text)], [])


class Live(unittest.TestCase):
    """The daily scan: `now` is the clock, `vm` what the VM answers."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.vm = mock.Mock(return_value=answer(report()))
        self.games = {"schema": 1, "launcher": {"version": "4.0.0", "url": publish.LAUNCHER_URL, "sha256": SHA,
                                                "size": len(DATA)},
                      "games": [{"id": "g", "name": "G", "exe": "G.exe", "steam_appid": 0, "launcher": "l.exe",
                                 "manifest": "https://ffbcoop.com/g/manifest.json"}]}
        self.fetch = mock.Mock(return_value=DATA)
        for p in (mock.patch.object(ds, "STATE_DIR", os.path.join(self.tmp.name, "state")),
                  mock.patch.object(ds, "run_in_vm", self.vm),
                  mock.patch.object(publish, "fetch_live_games", lambda: self.games),
                  mock.patch.object(publish, "fetch", self.fetch)):
            p.start()
            self.addCleanup(p.stop)

    def main(self, *args, day=1):
        out = io.StringIO()
        now = datetime.datetime(2027, 1, day, 9, 0).astimezone()
        with mock.patch.object(ds.datetime, "datetime", mock.Mock(now=lambda: now)), contextlib.redirect_stdout(out):
            rc = ds.main(list(args))
        return rc, out.getvalue()

    def flag(self):
        self.vm.return_value = answer(report(scan_exit=2, scan_text=threat("Trojan:Win32/Yomal!rfn")))

    def test_clean_flagged_and_not_scanned_differ_in_exit_code_and_words(self):
        rc, out = self.main("--live")
        self.assertEqual(rc, 0)
        self.assertIn("found no threats in the published launcher 4.0.0", out)
        self.assertEqual(self.vm.call_args[0][0], DATA)
        self.vm.return_value = (71, "")
        rc, out = self.main("--live")
        self.assertEqual(rc, 2)
        self.assertIn("NOT SCANNED", out)
        self.flag()
        rc, out = self.main("--live")
        self.assertEqual(rc, 1)
        self.assertIn("Trojan:Win32/Yomal!rfn", out)
        with open(os.path.join(ds.STATE_DIR, "log.jsonl")) as f:
            self.assertEqual([json.loads(l)["verdict"] for l in f], [ds.CLEAN, ds.NOT_SCANNED, ds.FLAGGED])

    def test_a_file_that_is_not_the_published_one_is_not_scanned(self):
        for data in (b"other bytes", None):
            self.fetch.return_value = data
            self.assertEqual(self.main("--live")[0], 2)
        self.games = None
        self.assertEqual(self.main("--live")[0], 2)
        self.vm.assert_not_called()

    def test_if_due_scans_once_a_day(self):
        for day, scans in ((1, 1), (1, 1), (2, 2), (2, 2)):
            self.assertEqual(self.main("--live", "--if-due", day=day)[0], 0)
            self.assertEqual(self.vm.call_count, scans)

    def test_if_due_repeats_a_detection_and_retries_a_failed_scan(self):
        self.vm.return_value = (71, "")
        self.assertEqual(self.main("--live", "--if-due")[0], 2)
        self.flag()
        for _ in range(2):
            rc, out = self.main("--live", "--if-due")
            self.assertEqual(rc, 1)
            self.assertIn("Trojan:Win32/Yomal!rfn", out)
        self.assertEqual(self.vm.call_count, 2)

    def test_a_failed_scan_does_not_hide_a_detection(self):
        self.flag()
        self.main("--live")
        clean, failed = answer(report()), (71, "")
        for day in (2, 3):
            self.vm.return_value = failed
            for args in (("--live", "--if-due"), ("--status",)):
                rc, out = self.main(*args, day=day)
                self.assertEqual(rc, 1)
                self.assertIn("Trojan:Win32/Yomal!rfn", out)
                self.assertIn("NOT SCANNED", out)
        self.fetch.return_value = None   # nor one whose download failed
        self.assertEqual(self.main("--live", day=3)[0], 1)
        self.fetch.return_value = DATA
        self.vm.return_value = clean
        self.assertEqual(self.main("--live", day=3)[0], 0)
        self.vm.return_value = failed
        self.assertEqual(self.main("--live", day=4)[0], 2)

    def test_if_due_scans_a_launcher_published_since(self):
        self.flag()
        self.assertEqual(self.main("--live", "--if-due")[0], 1)
        new = b"MZ the next launcher"
        self.games["launcher"].update(version="5.0.0", sha256=hashlib.sha256(new).hexdigest(), size=len(new))
        self.fetch.return_value = new
        self.vm.return_value = (71, "")
        self.assertEqual(self.main("--live", "--if-due")[0], 2)   # the old one's detection is not the new one's
        self.assertEqual(self.vm.call_args[0][0], new)

    def test_a_crash_is_not_a_detection(self):
        self.assertEqual(self.main(os.path.join(self.tmp.name, "no such file"))[0], 2)
        with open(os.path.join(self.tmp.name, "file"), "w"):
            pass
        with mock.patch.object(ds, "STATE_DIR", os.path.join(self.tmp.name, "file")):
            self.assertEqual(self.main("--live")[0], 2)

    def test_status_says_when_the_daily_scan_has_stopped(self):
        self.assertEqual(self.main("--status")[0], 2)
        self.main("--live")
        self.assertEqual(self.main("--status")[0], 0)
        self.assertEqual(self.main("--status", day=2)[0], 2)
        self.flag()
        self.main("--live")
        self.assertEqual(self.main("--status", day=2)[0], 1)   # an old detection is still one
        self.assertEqual(self.vm.call_count, 2)
        with open(os.path.join(ds.STATE_DIR, "last.json"), "w") as f:
            f.write("{half")
        self.assertEqual(self.main("--status")[0], 2)


if __name__ == "__main__":
    unittest.main()
