"""Unit tests for tools/vm_dev_sweep.ps1 (#88): which copies of the dev password fail a dev build's sweep.

Windows only: each case runs the real script with Windows PowerShell, sent as tools/vm_dev_build.sh sends it, on a
sandbox of its own. The script's fixed places (C:\\src, C:\\Windows\\Temp, the user profile) are pointed into that
sandbox and the helper processes it stops get a name nothing has, so a case touches nothing of the computer's. The
password is made up; the real one is never read. The cases run side by side, since each is a slow PowerShell start.

    python -m unittest discover -s tests -p test_dev_sweep.py
"""
import base64, concurrent.futures, datetime, os, subprocess, tempfile, unittest

SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "vm_dev_sweep.ps1")
PW = "made-Up-pw-88"
KNOWN = r"home\.config\coopmods\ffb-dev-password"
TREE = r"src\ffb-coop-devbuild"
# Every place the sweep searches, and near misses of the known path: same name elsewhere, same folder other name.
COPIES = [r"home\.config\coopmods\ffb-dev-password.bak", r"home\.config\coopmods\old\ffb-dev-password",
          r"home\.config\ffb-dev-password", r"home\coopmods\ffb-dev-password", r"home\notes.txt",
          r"src\ffb-coop\.config\coopmods\ffb-dev-password", r"src\other\a.log", r"wintemp\b.tmp"]


def utc(offset_s=0):
    t = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(seconds=offset_s)
    return t.strftime("%Y-%m-%dT%H:%M:%SZ")


def sweep(files, built=False, stdin=PW + "\n", clock_off_s=0, lock=None):
    """Runs the sweep on a sandbox holding `files` {path: text}: (exit code, output, {path: text} left after)."""
    with tempfile.TemporaryDirectory() as box:
        box = os.path.realpath(box)
        for d in ("home", "src", "wintemp"):
            os.mkdir(os.path.join(box, d))
        subprocess.run(["git", "init", "-q", os.path.join(box, "src", "ffb-coop")], check=True)
        for path, text in files.items():
            full = os.path.join(box, path)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w", encoding="utf-8", newline="") as f:
                f.write(text)
        with open(SCRIPT, encoding="utf-8") as f:
            ps = f.read()
        for old, new in (("'C:\\src", f"'{box}\\src"), ("'C:\\Windows\\Temp'", f"'{box}\\wintemp'"),
                         ("mspdbsrv, vctip, MSBuild", "ffb-no-such-process"), ("@SINCE@", utc(-600)),
                         ("@BUILT@", "1" if built else "0"), ("@MACNOW@", utc(clock_off_s))):
            assert old in ps, f"{old} is not in the script: the sandbox would not hold"
            ps = "\n".join(line if line.startswith("#") else line.replace(old, new) for line in ps.split("\n"))
        held = open(os.path.join(box, lock)) if lock else None   # Python's open lets nobody delete the file
        try:
            r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-EncodedCommand",
                                base64.b64encode(ps.encode("utf-16-le")).decode()],
                               input=stdin, capture_output=True, text=True, errors="replace", timeout=240,
                               env=dict(os.environ, USERPROFILE=os.path.join(box, "home")))
        finally:
            if held:
                held.close()
        left = {}
        for path in files:
            if os.path.exists(os.path.join(box, path)):
                with open(os.path.join(box, path), encoding="utf-8", newline="") as f:
                    left[path] = f.read()
        return r.returncode, (r.stdout + r.stderr).replace(box + "\\", ""), left


CASES = {
    "nothing": dict(files={}),
    "known": dict(files={KNOWN: PW}),
    "known_other_case": dict(files={r"home\.config\CoopMods\FFB-dev-password": PW}),
    "known_and_copies": dict(files={KNOWN: PW, **{c: "x " + PW for c in COPIES}}),
    "look_alike": dict(files={KNOWN: PW, KNOWN + "\u00ad": PW}),   # the known name and an invisible soft hyphen
    "copies": dict(files={c: PW for c in COPIES}),
    "built": dict(files={KNOWN: PW, TREE + r"\a.obj": PW}, built=True),
    "built_blind": dict(files={KNOWN: PW, TREE + r"\a.obj": "nothing"}, built=True),
    "no_password": dict(files={KNOWN: PW, TREE + r"\a.obj": PW}, stdin=""),
    "locked_tree": dict(files={KNOWN: PW, TREE + r"\a.obj": PW}, built=True, lock=TREE + r"\a.obj"),
    "clock_off": dict(files={KNOWN: PW}, clock_off_s=3600),
}


@unittest.skipUnless(os.name == "nt", "vm_dev_sweep.ps1 runs in Windows PowerShell only")
class Sweep(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            runs = {name: pool.submit(sweep, **case) for name, case in CASES.items()}
        cls.runs = {name: run.result() for name, run in runs.items()}

    def lines(self, name, word):
        return sorted(l[len(word) + 1:] for l in self.runs[name][1].splitlines() if l.startswith(word + " "))

    def check_exit(self, name, code):
        self.assertEqual(self.runs[name][0], code, self.runs[name][1])

    def test_the_known_file_alone_passes_and_is_named(self):
        for name, path in (("known", KNOWN), ("known_other_case", r"home\.config\CoopMods\FFB-dev-password")):
            with self.subTest(name):
                self.check_exit(name, 0)
                self.assertEqual(self.lines(name, "HOLDS"), [])   # the copies cases below find HOLDS lines
                known = self.lines(name, "KNOWN")
                self.assertEqual(len(known), 1, self.runs[name][1])
                self.assertTrue(known[0].startswith(path + " "), known)
                self.assertIn(": 0 hold the password, 1 known,", self.runs[name][1])
                self.assertEqual(self.runs[name][2], {path: PW})   # left as it was

    def test_a_copy_anywhere_else_fails_and_is_named(self):
        for name, known in (("copies", 0), ("known_and_copies", 1)):
            with self.subTest(name):
                self.check_exit(name, 1)
                self.assertEqual(self.lines(name, "HOLDS"), sorted(COPIES))
                self.assertEqual(len(self.lines(name, "KNOWN")), known)
                self.assertIn(f": {len(COPIES)} hold the password,", self.runs[name][1])

    def test_a_name_that_only_looks_like_the_known_one_fails(self):
        self.check_exit("look_alike", 1)
        self.assertEqual([len(self.lines("look_alike", w)) for w in ("HOLDS", "KNOWN")], [1, 1])

    def test_no_copy_at_all_passes(self):
        self.check_exit("nothing", 0)
        self.assertEqual(self.lines("nothing", "KNOWN") + self.lines("nothing", "HOLDS"), [])
        self.assertIn(": 0 hold the password,", self.runs["nothing"][1])

    def test_the_other_exit_codes_stand_with_the_known_file_there(self):
        for name, code, says in (("built", 0, "CONTROL build tree: 1 file(s), 1 hold the password"),
                                 ("built_blind", 6, "FAIL the search found the password nowhere"),
                                 ("no_password", 3, "FAIL no dev password on standard input"),
                                 ("locked_tree", 7, "FAIL could not remove " + TREE),
                                 ("clock_off", 8, "FAIL the VM clock is more than 5 minutes off")):
            with self.subTest(name):
                self.check_exit(name, code)
                self.assertIn(says, self.runs[name][1])
                self.assertEqual(self.runs[name][2].get(KNOWN), PW)
                self.assertEqual(TREE + r"\a.obj" in self.runs[name][2], name == "locked_tree")

    def test_the_password_is_never_printed(self):
        for name, (_, output, _) in self.runs.items():
            with self.subTest(name):
                self.assertIn("CLOCK the VM is ", output)   # the script did run and its output was read
                self.assertNotIn(PW, output)


if __name__ == "__main__":
    unittest.main()
