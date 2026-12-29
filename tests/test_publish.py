"""Unit tests for tools/publish.py and tools/signing.py: the games.json writer, its signature and their
refusals. No network, no exe needed, and never the real signing key: setUpModule points COOPMODS_SIGNING_KEY at
RFC 8032's TEST 1 key and makes that the one trusted key. No VM either: Defender's scan (#73) answers "clean" unless a
test says otherwise. The made-up exes here carry no Authenticode signature (#71), so its check passes them all, but in
ExeSignature, which runs the real one.

    python -m unittest discover -s tests -p "test_*.py"
"""
import contextlib, copy, datetime, hashlib, io, json, os, struct, sys, tempfile, unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import authenticode  # noqa: E402
import authenticode_test_exe as made  # noqa: E402
import defender_scan  # noqa: E402
import publish  # noqa: E402
import signing  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# RFC 8032 section 7.1: TEST 1 (the test key) signs the empty message, TEST 2 is a key nobody trusts.
TEST_SEED = bytes.fromhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")
TEST_PUB = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
RFC_SIG_EMPTY = ("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b4"
                 "6bd25bf5f0595bbe24655141438e7a100b")
OTHER_SEED = bytes.fromhex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb")
OTHER_PUB = "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c"
# The key generated for coopmods on 2026-10-01, as docs/SPEC.md "Signatures" names it.
COOPMODS_PUB = "43706304f0fae090f7a2afd96e06d207ab193ea52a527d6576073ce281b30a59"
TAB_PUB = "1283a33131f8652a3d75b124f5658d5cb7cc0c628e03243951dc9af8fb81e839"   # They Are Billions co-op (Simon)
TAB_DEV_MANIFEST_URL = "https://tab.ffbcoop.com/update/dev/manifest.json"
TAB_MANIFEST_URL = "https://tab.ffbcoop.com/update/manifest.json"   # the public one, confirmed on #67

REAL_TRUSTED_KEYS = signing.trusted_keys
_module = {}


def write_key(path, seed, mode=0o600):
    with open(path, "wb") as f:
        f.write(seed)
    os.chmod(path, mode)
    return path


WINDOWS_SAYS = {"status": "Valid", "message": "Signature verified.", "publisher": "CN=Us", "stamper": "CN=Microsoft",
                "signtool_exit": 0, "signtool_text": ""}   # the exe's signature, as defender_scan.ps1 reports it (#71)
REAL_CHECK = authenticode.check


def scanned(verdict, detail, data, windows=WINDOWS_SAYS):
    return dict(defender_scan.result(verdict, detail, hashlib.sha256(data).hexdigest(), "1.469.10.0"), signature=windows)


def setUpModule():
    _module["tmp"] = tempfile.TemporaryDirectory()
    key = write_key(os.path.join(_module["tmp"].name, "signing.key"), TEST_SEED)
    _module["patches"] = [mock.patch.dict(os.environ, {signing.KEY_ENV: key}),
                          mock.patch.object(signing, "trusted_keys", return_value=[TEST_PUB]),
                          # The test key may sign every name, as Martin's key does (#23).
                          mock.patch.object(signing, "key_rules", return_value=[(TEST_PUB, "*")]),
                          mock.patch.object(authenticode, "check", return_value=authenticode.Signature(
                              "Us", ["1.2.3"], datetime.datetime(2026, 12, 29), "0" * 64)),
                          mock.patch.object(defender_scan, "scan_bytes", side_effect=lambda data, who="":
                                            scanned(defender_scan.CLEAN, "found no threats", data))]
    for p in _module["patches"]: p.start()


def tearDownModule():
    for p in _module["patches"]: p.stop()
    _module["tmp"].cleanup()


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def fake_exe(file_ver=(1, 2, 3, 0), prod_ver=None, pad=b"MZ" + b"\0" * 200):
    """Bytes with a VS_FIXEDFILEINFO in them, laid out by hand (not by the code under test)."""
    prod_ver = prod_ver or file_ver
    ms = lambda v: (v[0] << 16) | v[1]
    ls = lambda v: (v[2] << 16) | v[3]
    info = struct.pack("<13I", 0xFEEF04BD, 0x00010000, ms(file_ver), ls(file_ver),
                       ms(prod_ver), ls(prod_ver), 0x3F, 0, 0x40004, 1, 0, 0, 0)
    return pad + info + b"\0" * 64


GAMES_IN = {"schema": 1, "games": [{
    "id": "mewgenics", "name": "Mewgenics", "exe": "Mewgenics.exe", "steam_appid": 0,
    "manifest": "https://mewgenics.ffbcoop.com/update/manifest.json", "launcher": "mewcoop_loader.exe"}]}


class ExeVersion(unittest.TestCase):
    def test_reads_major_minor_patch(self):
        self.assertEqual(publish.exe_version(fake_exe((1, 10, 7, 0))), "1.10.7")

    def test_build_part_ignored(self):
        self.assertEqual(publish.exe_version(fake_exe((2, 0, 1, 99))), "2.0.1")

    def test_no_version_resource_refused(self):
        with self.assertRaises(publish.Refused):
            publish.exe_version(b"MZ" + b"\0" * 500)

    def test_file_and_product_version_disagree_refused(self):
        with self.assertRaises(publish.Refused):
            publish.exe_version(fake_exe((1, 0, 0, 0), (1, 0, 1, 0)))


class Writer(unittest.TestCase):
    def test_launcher_block_is_the_exe_bytes(self):
        data = fake_exe((1, 0, 0, 0))
        doc = publish.build_games_json(copy.deepcopy(GAMES_IN), data)
        self.assertEqual(doc["schema"], 1)
        self.assertEqual(doc["launcher"], {
            "version": "1.0.0", "url": "https://ffbcoop.com/launcher/FFB%20Co-op.exe",
            "sha256": hashlib.sha256(data).hexdigest(), "size": len(data)})
        self.assertEqual(doc["games"], GAMES_IN["games"])
        self.assertEqual(publish.validate_games_json(doc), [])

    def test_checked_in_source_is_valid(self):
        games_in = load(os.path.join(REPO, "site", "games.json.in"))
        doc = publish.build_games_json(games_in, fake_exe())
        self.assertEqual(publish.validate_games_json(doc), [])

    def test_checked_in_lists_do_not_name_the_servers_old_name(self):
        # #74: no list we publish names coopmods.com -- the two lists in the repo as they are written, in any
        # letter case, and the games.json built from each.
        for name in ("games.json.in", "dev-games.json.in"):
            path = os.path.join(REPO, "site", name)
            with self.subTest(name=name):
                with open(path, encoding="utf-8") as f:
                    self.assertNotIn("coopmods.com", f.read().lower())
                self.assertNotIn("coopmods.com", publish.dumps(publish.build_games_json(load(path), fake_exe())).lower())
        self.assertEqual(sorted(n for n in os.listdir(os.path.join(REPO, "site")) if n.endswith(".in")),
                         ["dev-games.json.in", "games.json.in"])   # a third list gets its own line above

    def test_list_naming_the_servers_old_name_refused(self):
        # #74: wherever the name stands in the file that would go up, in any letter case.
        def with_game(**change):
            g = copy.deepcopy(GAMES_IN)
            g["games"][0].update(change)
            return g
        for games_in in (with_game(manifest="https://mewgenics.coopmods.com/update/manifest.json"),   # as before #35
                         with_game(manifest="https://coopmods.com/update/manifest.json"),
                         with_game(manifest="https://WWW.CoopMods.COM/update/manifest.json"),
                         with_game(name="Mewgenics (coopmods.com)")):
            with self.subTest(game=games_in["games"][0]), self.assertRaises(publish.Refused) as r:
                publish.build_games_json(games_in, fake_exe())
            self.assertIn("would name coopmods.com, the server's old name", str(r.exception))
        launcher = {"version": "1.0.0", "url": "https://coopmods.com/launcher/FFB%20Co-op.exe", "sha256": "0" * 64, "size": 1}
        with self.assertRaises(publish.Refused):
            publish.build_games_json(copy.deepcopy(GAMES_IN), launcher=launcher)
        # control: the same lists on ffbcoop.com are built, and the folder name alone is not the server's name
        publish.build_games_json(with_game(manifest="https://mewgenics.ffbcoop.com/update/manifest.json"), fake_exe())
        publish.build_games_json(with_game(name="Mewgenics (coopmods)"), fake_exe())
        publish.check_no_old_name('{"url": "https://ffbcoop.com/x"}', "games.json")

    def test_source_with_launcher_block_refused(self):
        g = copy.deepcopy(GAMES_IN); g["launcher"] = {"version": "9.9.9"}
        with self.assertRaises(publish.Refused):
            publish.build_games_json(g, fake_exe())

    def test_empty_games_refused(self):
        g = copy.deepcopy(GAMES_IN); g["games"] = []
        with self.assertRaises(publish.Refused):
            publish.build_games_json(g, fake_exe())

    def test_invalid_game_refused(self):
        for key, bad in (("exe", "..\\Mewgenics.exe"), ("exe", "CON.exe"), ("launcher", "loader.dll"),
                         ("id", "Mew"), ("steam_appid", -1), ("manifest", "http://x/m.json"), ("name", "")):
            g = copy.deepcopy(GAMES_IN); g["games"][0][key] = bad
            with self.subTest(key=key, bad=bad), self.assertRaises(publish.Refused):
                publish.build_games_json(g, fake_exe())

    def test_exe_suffix_any_letter_case_accepted(self):
        # Martin, 2026-09-25 12:53 (#3): "yes to the letter case" -- .exe in any case.
        for key, name in (("launcher", "mewcoop_loader.EXE"), ("launcher", "Loader.Exe"), ("exe", "MEWGENICS.EXE")):
            g = copy.deepcopy(GAMES_IN); g["games"][0][key] = name
            with self.subTest(key=key, name=name):
                self.assertEqual(publish.build_games_json(g, fake_exe())["games"][0][key], name)

    def test_duplicate_exe_any_case_refused(self):
        g = copy.deepcopy(GAMES_IN)
        g["games"].append(dict(g["games"][0], id="other", exe="MEWGENICS.EXE"))
        with self.assertRaises(publish.Refused):
            publish.build_games_json(g, fake_exe())


class SignedAs(unittest.TestCase):
    """#23: every file this repo signs names itself in "signed_as", inside the signed bytes, and a public publish
    refuses while a listed game's live manifest does not."""

    MANIFEST_URL = GAMES_IN["games"][0]["manifest"]

    def setUp(self):
        self.key = signing.load_trusted_key(REPO)   # the RFC 8032 test key (setUpModule)
        self.doc = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((1, 0, 0, 0)))

    def serve(self, manifest, sig=None, sig_key=None):
        """A fetch that answers the manifest (a dict, or bytes as they are) and its .sig."""
        data = manifest if isinstance(manifest, (bytes, type(None))) else json.dumps(manifest).encode()
        if sig is None and data is not None:
            sig = signing.sign_bytes(data, sig_key or self.key).encode()
        pages = {self.MANIFEST_URL: data, self.MANIFEST_URL + ".sig": sig}
        return mock.patch.object(publish, "fetch", side_effect=lambda url, timeout=20: pages[url])

    def test_games_json_names_itself(self):
        self.assertEqual(self.doc["signed_as"], "games.json")
        self.assertEqual(list(self.doc)[:2], ["schema", "signed_as"])
        launcher = {"version": "1.0.1", "url": DEV_LAUNCHER_URL, "sha256": "0" * 64, "size": 1}
        dev = publish.build_games_json(load(publish.DEV_GAMES_IN), launcher=launcher,
                                       signed_as=publish.DEV_GAMES_SIGNED_AS)
        self.assertEqual(dev["signed_as"], "dev games.json")

    def test_names_are_the_launchers(self):
        # The same strings src/signature.cpp builds (test_signature checks that side).
        self.assertEqual(signing.games_json_signed_as(), "games.json")
        self.assertEqual(signing.games_json_signed_as("dev"), "dev games.json")
        self.assertEqual(signing.manifest_signed_as("mewgenics"), "mewgenics manifest")
        self.assertEqual(signing.signature_url("https://h/u/manifest.json?x=1#y"), "https://h/u/manifest.json.sig")

    def test_source_with_signed_as_refused(self):
        g = copy.deepcopy(GAMES_IN)
        g["signed_as"] = "games.json"
        with self.assertRaises(publish.Refused):
            publish.build_games_json(g, fake_exe())

    def test_validation(self):
        self.assertEqual(publish.validate_games_json(self.doc), [])
        old = copy.deepcopy(self.doc)
        del old["signed_as"]   # a games.json from before #23 is still valid, so the live comparison still runs
        self.assertEqual(publish.validate_games_json(old), [])
        self.doc["signed_as"] = 1
        self.assertEqual(publish.validate_games_json(self.doc), ["signed_as is not a string"])

    def test_live_comparison_reads_a_live_file_from_before_23(self):
        live = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((2, 0, 0, 0), pad=b"v2"))
        del live["signed_as"]
        with self.assertRaises(publish.Refused):
            publish.check_against_live(self.doc, live)   # 1.0.0 under a live 2.0.0: still refused

    def test_package_manifest_names_its_game(self):
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "mewcoop_loader.exe"), "wb") as f:
                f.write(b"loader")
            m = publish.build_package_manifest("mewgenics", d, "77.0.1")
        self.assertEqual(m["signed_as"], "mewgenics manifest")

    def test_live_manifest_with_its_name_passes(self):
        with self.serve({"signed_as": "mewgenics manifest", "version": "1", "files": []}):
            publish.check_manifest_names(self.doc, [TEST_PUB], dry_run=False)

    def test_live_manifest_problems_refused(self):
        right = {"signed_as": "mewgenics manifest", "version": "1", "files": []}
        cases = {
            "no signed_as (Mewgenics' manifest before #23)": dict(manifest={"version": "1", "files": []}),
            "another game's name": dict(manifest=dict(right, signed_as="tab manifest")),
            "signed by a key nobody trusts": dict(
                manifest=right, sig_key=signing._ed25519()[0].Ed25519PrivateKey.from_private_bytes(OTHER_SEED)),
            "no .sig": dict(manifest=right, sig=b""),
            "not there": dict(manifest=None),
            "not JSON": dict(manifest=b"<html>"),
        }
        for what, c in cases.items():
            with self.subTest(what), self.serve(**c):
                with self.assertRaises(publish.Refused) as e:
                    publish.check_manifest_names(self.doc, [TEST_PUB], dry_run=False)
                self.assertIn("mewgenics: " + self.MANIFEST_URL, str(e.exception))

    def test_live_manifest_problem_only_warns_on_a_dry_run(self):
        with self.serve({"version": "1", "files": []}):
            publish.check_manifest_names(self.doc, [TEST_PUB], dry_run=True)

    def test_unreadable_live_manifest_refused(self):
        with mock.patch.object(publish, "fetch", side_effect=OSError("no route to host")):
            with self.assertRaises(publish.Refused):
                publish.check_manifest_names(self.doc, [TEST_PUB], dry_run=False)

    def test_real_publish_refuses_before_uploading(self):
        with tempfile.TemporaryDirectory() as d:
            exe = os.path.join(d, "FFB Co-op.exe")
            with open(exe, "wb") as f:
                f.write(fake_exe((1, 0, 0, 0)))
            run = mock.Mock(side_effect=AssertionError("uploaded"))
            with mock.patch.object(publish, "run_gates"), mock.patch.object(publish, "run", run), \
                    mock.patch.object(publish, "fetch_live_games", return_value=None), \
                    self.serve({"version": "1", "files": []}):
                games_in = os.path.join(d, "games.json.in")
                with open(games_in, "w", encoding="utf-8") as f:
                    json.dump(GAMES_IN, f)
                err = io.StringIO()
                with contextlib.redirect_stderr(err):
                    self.assertEqual(publish.main(["--exe", exe, "--games-in", games_in,
                                                   "--out", os.path.join(d, "games.json")]), 1)
            run.assert_not_called()
            self.assertIn('says "signed_as": null, not "mewgenics manifest"', err.getvalue())


class KeyNames(unittest.TestCase):
    """#23 review, finding 1: each trusted key may sign only the names its src/trusted_keys.h rows allow. TEST 2 plays
    a game's own key that may sign only "tab manifest"."""

    RULES = [(TEST_PUB, "*"), (OTHER_PUB, "tab manifest")]

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.game_key = signing._ed25519()[0].Ed25519PrivateKey.from_private_bytes(OTHER_SEED)
        self.patches = [mock.patch.object(signing, "key_rules", return_value=self.RULES),
                        mock.patch.object(signing, "trusted_keys", return_value=[TEST_PUB, OTHER_PUB])]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def file(self, doc):
        path = os.path.join(self.tmp.name, "f.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write(doc if isinstance(doc, str) else json.dumps(doc))
        return path

    def test_real_rows(self):
        # Martin's key, every name; the They Are Billions key, its own manifest only (SPEC "Where the keys live").
        self.assertEqual(signing._rows(REPO), [(COOPMODS_PUB, "*"), (TAB_PUB, "theyarebillions manifest")])
        rules = signing._rows(REPO)
        self.assertTrue(signing.may_sign(TAB_PUB, "theyarebillions manifest", rules))
        for name in ("games.json", "dev games.json", "mewgenics manifest", None):
            self.assertFalse(signing.may_sign(TAB_PUB, name, rules), name)

    def test_may_sign(self):
        for name in ("games.json", "dev games.json", "mewgenics manifest", "tab manifest", None):
            self.assertTrue(signing.may_sign(TEST_PUB, name))
        self.assertTrue(signing.may_sign(OTHER_PUB, "tab manifest"))
        for name in ("games.json", "dev games.json", "mewgenics manifest", "Tab manifest", None):
            with self.subTest(name=name):
                self.assertFalse(signing.may_sign(OTHER_PUB, name))
        self.assertFalse(signing.may_sign("ab" * 32, "tab manifest"))   # a key with no row

    def test_game_key_signs_only_its_own_manifest(self):
        ok = self.file({"signed_as": "tab manifest", "files": []})
        self.assertTrue(os.path.exists(signing.sign_file(ok, self.game_key)))
        for doc in ({"signed_as": "games.json"}, {"signed_as": "dev games.json"},
                    {"signed_as": "mewgenics manifest"}, {"files": []}, "not json"):
            with self.subTest(doc=doc):
                path = self.file(doc)
                if os.path.exists(path + ".sig"):
                    os.remove(path + ".sig")
                with self.assertRaises(signing.SigningError):
                    signing.sign_file(path, self.game_key)
                self.assertFalse(os.path.exists(path + ".sig"))

    def test_verify_says_bad_for_a_name_the_key_may_not_sign(self):
        path = self.file({"signed_as": "games.json"})
        with open(path, "rb") as f:
            data = f.read()
        with open(path + ".sig", "w") as f:
            f.write(signing.sign_bytes(data, self.game_key))   # a valid signature, by the wrong key
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(signing.main(["verify", path]), 1)
        self.assertIn("BAD", out.getvalue())

    def test_publish_with_a_game_key_refused(self):
        exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        with open(exe, "wb") as f:
            f.write(fake_exe((1, 0, 0, 0)))
        key = write_key(os.path.join(self.tmp.name, "game.key"), OTHER_SEED)
        err = io.StringIO()
        with mock.patch.dict(os.environ, {signing.KEY_ENV: key}), mock.patch.object(publish, "run_gates"), \
                mock.patch.object(publish, "fetch_live_games", return_value=None), \
                mock.patch.object(publish, "check_manifest_names"), contextlib.redirect_stderr(err):
            self.assertEqual(publish.main(["--exe", exe, "--out", os.path.join(self.tmp.name, "games.json"),
                                           "--dry-run"]), 1)
        self.assertIn('may not sign a file with "signed_as": "games.json"', err.getvalue())

    def test_live_manifest_signed_by_another_games_key_refused(self):
        doc = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((1, 0, 0, 0)))
        url = GAMES_IN["games"][0]["manifest"]
        data = json.dumps({"signed_as": "mewgenics manifest", "files": []}).encode()
        pages = {url: data, url + ".sig": signing.sign_bytes(data, self.game_key).encode()}
        with mock.patch.object(publish, "fetch", side_effect=lambda u, timeout=20: pages[u]):
            with self.assertRaises(publish.Refused) as e:
                publish.check_manifest_names(doc, [TEST_PUB, OTHER_PUB], dry_run=False)
        self.assertIn('a key that may not sign "mewgenics manifest"', str(e.exception))


class PlainName(unittest.TestCase):
    def test_rule(self):
        for ok in ("Mewgenics.exe", "mewcoop_loader.exe", "a b.exe"):
            self.assertIsNone(publish.plain_name_problem(ok), ok)
        for bad in ("", ".", "..", "a/b.exe", "a\\b.exe", "c:x.exe", "a..b.exe", " a.exe", "a.exe ",
                    "a.", "NUL", "com1.exe", "LPT9.txt", "a\x01.exe", "x" * 256):
            self.assertIsNotNone(publish.plain_name_problem(bad), repr(bad))

    def test_rule_after_16(self):
        # docs/SPEC.md "Network file-name rule" as PR #16 wrote it, the rule src/plain_name.cpp enforces.
        for ok in ("com10.exe", "COM0.exe", "console.exe", "nul_.exe", "clock.exe", "x" * 255,
                   "é" * 255):
            self.assertIsNone(publish.plain_name_problem(ok), repr(ok))
        for bad in ("a<b.exe", "a>b.exe", 'a"b.exe', "a|b.exe", "a?.exe", "a*.exe",   # < > " | ? *
                    "a\x00.exe", "a\x1f.exe", "a\x7f.exe",                             # 0x00-0x1F, 0x7F
                    "CONIN$", "conin$.exe", "CONOUT$.exe", "Clock$.txt",               # the $ devices
                    "COM¹.exe", "com²", "COM³.txt",                     # superscript 1 2 3
                    "LPT¹.exe", "lpt².exe", "LPT³",
                    "nul .txt", "CON  .exe", "com1 .exe", "clock$ .exe",               # stem's trailing spaces
                    "é" * 256):
            self.assertIsNotNone(publish.plain_name_problem(bad), repr(bad))


class AgainstLive(unittest.TestCase):
    def doc(self, ver, data):
        return publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe(ver, pad=data))

    def test_nothing_live_accepts(self):
        publish.check_against_live(self.doc((1, 0, 0, 0), b"a"), None)

    def test_newer_accepts(self):
        publish.check_against_live(self.doc((1, 0, 1, 0), b"b"), self.doc((1, 0, 0, 0), b"a"))

    def test_same_version_same_bytes_accepts(self):
        publish.check_against_live(self.doc((1, 0, 0, 0), b"a"), self.doc((1, 0, 0, 0), b"a"))

    def test_older_refused(self):
        with self.assertRaises(publish.Refused):
            publish.check_against_live(self.doc((1, 9, 0, 0), b"b"), self.doc((1, 10, 0, 0), b"a"))

    def test_same_version_different_bytes_refused(self):
        with self.assertRaises(publish.Refused):
            publish.check_against_live(self.doc((1, 0, 0, 0), b"b"), self.doc((1, 0, 0, 0), b"a"))


class DryRun(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        self.data = fake_exe((1, 0, 0, 0))
        with open(self.exe, "wb") as f:
            f.write(self.data)
        self.out = os.path.join(self.tmp.name, "games.json")
        self.patches = [mock.patch.object(publish, "run_gates"),
                        mock.patch.object(publish, "fetch_live_games", return_value=None),
                        mock.patch.object(publish, "check_manifest_names"),   # its own tests are in SignedAs
                        mock.patch.object(publish, "run", side_effect=AssertionError("dry run touched the server"))]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def test_writes_games_json_and_uploads_nothing(self):
        self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run"]), 0)
        doc = load(self.out)
        self.assertEqual(doc["launcher"]["sha256"], hashlib.sha256(self.data).hexdigest())
        self.assertEqual(doc["launcher"]["size"], len(self.data))

    def test_version_flag_disagreeing_with_exe_refused(self):
        self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run", "--version", "1.0.1"]), 1)
        self.assertFalse(os.path.exists(self.out))

    def test_missing_exe_refused(self):
        self.assertEqual(publish.main(["--exe", self.exe + ".nope", "--out", self.out, "--dry-run"]), 1)

    def test_list_naming_the_servers_old_name_refused_and_not_written(self):
        # #74: the public publish refuses such a list before it writes or signs anything, on a dry run too.
        games_in = os.path.join(self.tmp.name, "games.json.in")
        doc = copy.deepcopy(GAMES_IN)
        doc["games"][0]["manifest"] = "https://mewgenics.coopmods.com/update/manifest.json"
        with open(games_in, "w", encoding="utf-8") as f:
            json.dump(doc, f)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--games-in", games_in, "--dry-run"]), 1)
        self.assertIn("REFUSED: games.json would name coopmods.com, the server's old name", err.getvalue())
        self.assertFalse(os.path.exists(self.out))
        self.assertFalse(os.path.exists(self.out + ".sig"))


class Release(unittest.TestCase):
    """Release N is "N.0.0" (#24, docs/SPEC.md "Versions"); v1 is the first after the field's 0.1.0."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        self.out = os.path.join(self.tmp.name, "games.json")
        self.live = None
        self.patches = [mock.patch.object(publish, "run_gates"),
                        mock.patch.object(publish, "fetch_live_games", side_effect=lambda: self.live),
                        mock.patch.object(publish, "check_manifest_names"),   # its own tests are in SignedAs
                        mock.patch.object(publish, "run", side_effect=AssertionError("dry run touched the server"))]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def exe_says(self, ver):
        with open(self.exe, "wb") as f:
            f.write(fake_exe(ver))

    def main(self, *extra):
        return publish.main(["--exe", self.exe, "--out", self.out, "--dry-run", *extra])

    def test_release_number_is_n_0_0(self):
        self.assertEqual(publish.release_version("1"), "1.0.0")
        self.assertEqual(publish.release_version("2"), "2.0.0")
        self.assertEqual(publish.release_version("10"), "10.0.0")

    def test_not_a_release_number_refused(self):
        for bad in ("0", "01", "-1", "v1", "1.0", "1.0.0", "", " 1", "1 "):
            with self.assertRaises(publish.Refused, msg=repr(bad)):
                publish.release_version(bad)

    def test_release_1_writes_1_0_0(self):
        self.exe_says((1, 0, 0, 0))
        self.assertEqual(self.main("--release", "1"), 0)
        self.assertEqual(load(self.out)["launcher"]["version"], "1.0.0")

    def test_release_disagreeing_with_exe_refused(self):
        self.exe_says((1, 0, 0, 0))
        self.assertEqual(self.main("--release", "2"), 1)
        self.assertFalse(os.path.exists(self.out))

    def test_exe_not_a_release_version_refused(self):
        for ver in ((0, 1, 0, 0), (1, 0, 1, 0), (1, 1, 0, 0)):
            self.exe_says(ver)
            self.assertEqual(self.main(), 1, ver)
            self.assertFalse(os.path.exists(self.out), ver)

    def test_v1_over_the_live_0_1_0_accepted(self):
        self.live = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((0, 1, 0, 0), pad=b"old"))
        self.exe_says((1, 0, 0, 0))
        self.assertEqual(self.main("--release", "1"), 0)
        self.assertEqual(load(self.out)["launcher"]["version"], "1.0.0")

    def test_release_older_than_live_refused(self):
        self.live = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((2, 0, 0, 0), pad=b"v2"))
        self.exe_says((1, 0, 0, 0))
        self.assertEqual(self.main("--release", "1"), 1)
        self.assertFalse(os.path.exists(self.out))


class FakeServer:
    """Stands in for ssh/scp and for https: a dict of remote path -> bytes. It does what the commands
    say (scp copies the local file, `sha256sum`/`mv -f`/`rm -f`/`mkdir -p` act on the dict) and records
    every command, so a test sees what publish sent and in which order. `corrupt` makes scp deliver
    other bytes; `stale` makes https answer other bytes than the files on disk."""

    def __init__(self):
        self.files, self.cmds, self.corrupt, self.stale = {}, [], False, False

    def run(self, cmd, check=True):
        self.cmds.append(cmd)
        out, rc = "", 0
        if cmd[0] == "scp":
            local, target = cmd[-2], cmd[-1]
            with open(local, "rb") as f:
                data = f.read()
            self.files[target.split(":", 1)[1]] = data + (b"x" if self.corrupt else b"")
        else:
            shell = cmd[-1]
            if shell.startswith("sha256sum "):
                path = shell.split(" ", 1)[1]
                out = f"{hashlib.sha256(self.files[path]).hexdigest()}  {path}\n"
            elif shell.startswith("mv -f "):
                src, dst = shell[len("mv -f "):].split(" ", 1)
                self.files[dst.strip("'")] = self.files.pop(src)
            elif shell.startswith("rm -f "):
                self.files.pop(shell[len("rm -f "):], None)
            elif not shell.startswith("mkdir -p "):
                raise AssertionError(f"unexpected command {cmd}")
        if check and rc:
            raise publish.Refused("fake command failed")
        return mock.Mock(returncode=rc, stdout=out, stderr="")

    def fetch(self, url, timeout=20):
        path = {publish.URL + "/games.json": publish.REMOTE + "/games.json",
                publish.SIG_URL: publish.REMOTE + "/games.json.sig",
                publish.LAUNCHER_URL: publish.REMOTE + "/launcher/" + publish.EXE_NAME}[url]
        data = self.files.get(path)
        return None if data is None else (b"stale " + data if self.stale else data)

    def index(self, pred):
        return next(i for i, c in enumerate(self.cmds) if pred(c))


class Upload(unittest.TestCase):
    """A real (not --dry-run) publish against FakeServer: the upload order, the temporary names, the
    server-side sha256 check and the cookie-free verify."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        self.data = fake_exe((1, 0, 0, 0))
        with open(self.exe, "wb") as f:
            f.write(self.data)
        self.out = os.path.join(self.tmp.name, "games.json")
        self.server = FakeServer()
        self.patches = [mock.patch.object(publish, "run_gates"),
                        mock.patch.object(publish, "fetch_live_games", return_value=None),
                        mock.patch.object(publish, "check_manifest_names"),   # its own tests are in SignedAs
                        mock.patch.object(publish, "run", side_effect=self.server.run),
                        mock.patch.object(publish, "fetch", side_effect=self.server.fetch)]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def main(self):
        return publish.main(["--exe", self.exe, "--out", self.out])

    def test_exe_goes_up_before_games_json_under_temporary_names(self):
        self.assertEqual(self.main(), 0)
        s = self.server
        scps = [c for c in s.cmds if c[0] == "scp"]
        self.assertEqual(len(scps), 3)   # the exe, games.json.sig, games.json (#21)
        for c in scps:
            self.assertTrue(c[-1].split(":", 1)[1].startswith(publish.REMOTE + "/.upload-"), c)
        exe_mv = s.index(lambda c: c[-1].startswith("mv -f ") and c[-1].endswith(f"/launcher/{publish.EXE_NAME}'"))
        sig_mv = s.index(lambda c: c[-1].startswith("mv -f ") and c[-1].endswith("/games.json.sig'"))
        games_scp = s.index(lambda c: c[0] == "scp" and c[-2] == self.out)
        games_mv = s.index(lambda c: c[-1].startswith("mv -f ") and c[-1].endswith("/games.json'"))
        self.assertLess(exe_mv, games_scp)
        self.assertLess(sig_mv, games_mv)
        self.assertLess(games_scp, games_mv)
        self.assertEqual(s.files[publish.REMOTE + "/launcher/" + publish.EXE_NAME], self.data)
        # #74: what went up from the checked-in list does not name the server's old name
        self.assertNotIn("coopmods.com", s.files[publish.REMOTE + "/games.json"].decode().lower())
        self.assertEqual(json.loads(s.files[publish.REMOTE + "/games.json"]), load(self.out))
        self.assertTrue(signing.verify_bytes(s.files[publish.REMOTE + "/games.json"],
                                             s.files[publish.REMOTE + "/games.json.sig"], [TEST_PUB]))
        self.assertEqual([p for p in s.files if ".upload-" in p], [])

    def test_server_sha256_disagreeing_refused_and_nothing_moved(self):
        self.server.corrupt = True
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[-1].startswith("mv ")])
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp" and c[-2] == self.out])

    def test_live_answering_other_bytes_refused(self):
        self.server.stale = True
        self.assertEqual(self.main(), 1)

    def test_verify_live_refuses_other_bytes(self):
        doc = publish.build_games_json(copy.deepcopy(GAMES_IN), self.data)
        key = signing.load_private_key()
        sig = signing.sign_bytes(dumps_bytes(doc), key).encode()
        good = {publish.URL + "/games.json": dumps_bytes(doc), publish.LAUNCHER_URL: self.data, publish.SIG_URL: sig}
        publish.fetch.side_effect = lambda url, timeout=20: good[url]
        publish.verify_live(doc, [TEST_PUB])   # the right bytes pass
        other_key_sig = signing.sign_bytes(dumps_bytes(doc), signing._ed25519()[0].Ed25519PrivateKey
                                           .from_private_bytes(OTHER_SEED)).encode()
        for url, other in ((publish.LAUNCHER_URL, self.data + b"x"), (publish.LAUNCHER_URL, None),
                           (publish.URL + "/games.json", b'{"schema": 1}'), (publish.URL + "/games.json", None),
                           (publish.SIG_URL, None), (publish.SIG_URL, other_key_sig),
                           (publish.SIG_URL, publish.PLACEHOLDER)):
            answers = dict(good, **{url: other})
            publish.fetch.side_effect = lambda u, timeout=20, a=answers: a[u]
            with self.subTest(url=url, other=other), self.assertRaises(publish.Refused):
                publish.verify_live(doc, [TEST_PUB])

    def test_live_games_json_unreadable_refused_before_upload(self):
        publish.fetch_live_games.side_effect = OSError("no route to host")
        self.assertEqual(self.main(), 1)
        self.assertEqual(self.server.cmds, [])

    def defender_says(self, verdict, detail, *args):
        """-> (exit code, what it printed, the bytes scanned) of a publish while Defender answers this."""
        seen, err = [], io.StringIO()

        def scan(data, who=""):
            self.assertEqual(self.server.cmds, [])   # before the first byte goes up
            seen.append(data)
            return scanned(verdict, detail, data)
        with mock.patch.object(defender_scan, "scan_bytes", side_effect=scan), \
                contextlib.redirect_stderr(err), contextlib.redirect_stdout(err):
            rc = publish.main(["--exe", self.exe, "--out", self.out, *args])
        return rc, err.getvalue(), seen

    def test_exe_defender_flags_refused_before_upload_and_named(self):
        # #73, first Done bullet; a dry run refuses it too, and neither leaves a signed games.json behind.
        for args in ((), ("--dry-run",)):
            with self.subTest(args=args):
                rc, out, seen = self.defender_says(defender_scan.FLAGGED, "Trojan:Win32/Yomal!rfn", *args)
                self.assertEqual((rc, seen, self.server.cmds), (1, [self.data], []))
                self.assertIn("REFUSED", out)
                self.assertIn("Trojan:Win32/Yomal!rfn", out)
                self.assertFalse(os.path.exists(self.out) or os.path.exists(self.out + ".sig"))
        rc, _, seen = self.defender_says(defender_scan.CLEAN, "found no threats")   # the same exe, clean, goes up
        self.assertEqual((rc, seen), (0, [self.data]))
        self.assertEqual(self.server.files[publish.REMOTE + "/launcher/" + publish.EXE_NAME], self.data)

    def test_exe_that_could_not_be_scanned_refused_and_only_warned_about_on_a_dry_run(self):
        rc, out, seen = self.defender_says(defender_scan.NOT_SCANNED, "no report from the VM")
        self.assertEqual((rc, seen, self.server.cmds), (1, [self.data], []))
        self.assertIn("no report from the VM", out)
        rc, out, _ = self.defender_says(defender_scan.NOT_SCANNED, "no report from the VM", "--dry-run")
        self.assertEqual((rc, self.server.cmds), (0, []))
        self.assertIn("a real publish refuses", out)


class ExeSignature(unittest.TestCase):
    """#71: only an exe signed by us, unchanged and time-stamped is published, on either channel."""

    @classmethod
    def setUpClass(cls):
        cls.service = made.Service()

    tearDown = Upload.tearDown

    def setUp(self):
        Upload.setUp(self)   # the same server
        for name, value in (("check", REAL_CHECK), ("trusted_root", lambda: self.service.root.certificate),
                            ("EXPECTED_PUBLISHER", made.PUBLISHER_ID)):
            p = mock.patch.object(authenticode, name, value)
            p.start()
            self.addCleanup(p.stop)
        self.use(self.service.sign(made.exe()))

    def use(self, data):
        self.data = data
        with open(self.exe, "wb") as f:
            f.write(data)

    def publish(self, *args):
        """-> (exit code, output, whether anything was uploaded or games.json written)."""
        out = io.StringIO()
        self.server.cmds.clear()
        where = os.path.join(self.tmp.name, "out") if "--dev" in args else self.out
        with contextlib.redirect_stderr(out), contextlib.redirect_stdout(out), \
                mock.patch.object(publish, "fetch_live_dev_games", return_value=None), \
                mock.patch.object(publish, "check_dev_manifest_names"):
            rc = publish.main(["--exe", self.exe, "--out", where, *args])
        return rc, out.getvalue(), bool(self.server.cmds) or os.path.exists(where)

    def test_what_each_channel_refuses(self):
        other = self.service.new_publisher("Somebody else", usages=[made.CODE_SIGNING, "1.3.6.1.4.1.311.97.9.9"])
        for args, version in (((), (6, 0, 0, 0)), (("--dry-run",), (6, 0, 0, 0)), (("--dev",), (6, 0, 1, 0)),
                              (("--dev", "--dry-run"), (6, 0, 1, 0))):
            bare = made.exe(version)
            good = self.service.sign(bare)
            for data, why in ((bare, "not signed"), (good[:700] + b"!" + good[701:], "changed after it was signed"),
                              (self.service.sign(bare, publisher=other), "another publisher: Somebody else"),
                              (self.service.sign(bare, stamp=False), "no time stamp")):
                with self.subTest(args=args, why=why):
                    self.use(data)
                    rc, out, did = self.publish(*args)
                    self.assertEqual((rc, did), (1, False), out)
                    self.assertIn(why, out)
            with self.subTest(args=args), mock.patch.object(authenticode, "EXPECTED_PUBLISHER", None):
                self.use(good)
                rc, out, did = self.publish(*args)
                self.assertEqual((rc, did, "EXPECTED_PUBLISHER" in out), (1, False, True), out)

    def test_the_signed_bytes_are_what_is_scanned_named_and_uploaded(self):
        with mock.patch.object(defender_scan, "scan_bytes", side_effect=lambda data, who="":
                               scanned(defender_scan.CLEAN, "found no threats", data)) as scan:
            rc, out, _ = self.publish()
        self.assertEqual(rc, 0, out)
        self.assertEqual(scan.call_args.args[0], self.data)
        self.assertEqual(self.server.files[publish.REMOTE + "/launcher/" + publish.EXE_NAME], self.data)
        self.assertEqual((load(self.out)["launcher"]["sha256"], load(self.out)["launcher"]["size"]),
                         (hashlib.sha256(self.data).hexdigest(), len(self.data)))
        self.assertIn("unsigned sha256 " + hashlib.sha256(made.exe()).hexdigest(), out)

    def test_a_signed_dev_exe_passes_the_dry_run(self):
        self.use(self.service.sign(made.exe((6, 0, 1, 0))))
        rc, out, _ = self.publish("--dev", "--dry-run")
        self.assertEqual(rc, 0, out)
        self.assertIn("signed by Test publisher", out)

    def test_windows_does_not_agree(self):
        for windows in (None, dict(WINDOWS_SAYS, status="NotTrusted"), dict(WINDOWS_SAYS, stamper=""),
                        dict(WINDOWS_SAYS, signtool_exit=1)):
            for args in ((), ("--dry-run",)):
                with self.subTest(windows=windows, args=args), \
                        mock.patch.object(defender_scan, "scan_bytes", side_effect=lambda data, who="":
                                          scanned(defender_scan.CLEAN, "found no threats", data, windows)):
                    rc, out, did = self.publish(*args)
                    self.assertEqual((rc, did, "#71" in out), (1, False, True), out)


def dumps_bytes(doc):
    return publish.dumps(doc).encode("utf-8")


class Gates(unittest.TestCase):
    """run_gates for real, against a temporary tree standing in for the repo."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        os.makedirs(os.path.join(self.tmp.name, "tools"))
        self.exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        with open(self.exe, "wb") as f:
            f.write(fake_exe((1, 0, 0, 0)))
        self.out = os.path.join(self.tmp.name, "games.json")
        self.run = mock.Mock(side_effect=AssertionError("published past a failing gate"))
        self.patches = [mock.patch.object(publish, "REPO", self.tmp.name),
                        mock.patch.object(publish, "fetch_live_games", return_value=None),
                        mock.patch.object(publish, "fetch", side_effect=AssertionError("fetched")),
                        mock.patch.object(publish, "check_manifest_names"),   # its own tests are in SignedAs
                        mock.patch.object(publish, "check_sig_route"),   # its own tests are in Signing
                        mock.patch.object(publish, "run", self.run)]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def gate(self, name, body):
        with open(os.path.join(self.tmp.name, "tools", name), "w", newline="\n") as f:
            f.write("#!/bin/bash\n" + body + "\n")

    def main(self, *extra):
        return publish.main(["--exe", self.exe, "--out", self.out, *extra])

    def test_failing_gate_refused(self):
        self.gate("doc_rules.sh", "exit 0")
        self.gate("scan_rules.sh", "echo 'x.cpp:1: bad'; exit 3")
        self.assertEqual(self.main(), 1)
        self.run.assert_not_called()
        self.assertFalse(os.path.exists(self.out))

    def test_failing_gate_refused_on_dry_run_too(self):
        self.gate("doc_rules.sh", "exit 3")
        self.gate("scan_rules.sh", "exit 0")
        self.assertEqual(self.main("--dry-run"), 1)

    def test_missing_gate_refused(self):
        self.gate("doc_rules.sh", "exit 0")
        self.assertEqual(self.main(), 1)
        self.run.assert_not_called()
        self.assertFalse(os.path.exists(self.out))

    def test_passing_gates_let_it_through(self):
        # the control: the same tree with both gates green gets past the gates (to the fake upload)
        self.gate("doc_rules.sh", "exit 0")
        self.gate("scan_rules.sh", "exit 0")
        self.run.side_effect = publish.Refused("stop at the upload")
        self.assertEqual(self.main(), 1)
        self.run.assert_called()


class Signing(unittest.TestCase):
    """tools/signing.py and the signing step of publish (#21): the key it reads, what it refuses, and the
    .sig it writes. Expected signatures are RFC 8032's, not output of this code."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.exe = os.path.join(self.tmp.name, "FFB Co-op.exe")
        self.data = fake_exe((1, 0, 0, 0))
        with open(self.exe, "wb") as f:
            f.write(self.data)
        self.out = os.path.join(self.tmp.name, "games.json")
        self.server = FakeServer()
        self.patches = [mock.patch.object(publish, "run_gates"),
                        mock.patch.object(publish, "fetch_live_games", return_value=None),
                        mock.patch.object(publish, "check_manifest_names"),   # its own tests are in SignedAs
                        mock.patch.object(publish, "run", side_effect=self.server.run),
                        mock.patch.object(publish, "fetch", side_effect=self.server.fetch)]
        for p in self.patches: p.start()

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def key_env(self, path):
        return mock.patch.dict(os.environ, {signing.KEY_ENV: path})

    def assert_nothing_uploaded(self):
        self.assertEqual([c for c in self.server.cmds if c[0] in ("scp", "ssh")], [])

    def test_rfc8032_vector(self):
        key = signing.load_private_key()
        self.assertEqual(signing.public_hex(key), TEST_PUB)
        self.assertEqual(signing.sign_bytes(b"", key), RFC_SIG_EMPTY + "\n")

    def test_valid_missing_wrong_key_tampered(self):
        data = dumps_bytes(publish.build_games_json(copy.deepcopy(GAMES_IN), self.data))
        good = signing.sign_bytes(data, signing.load_private_key())
        other = signing.sign_bytes(data, signing._ed25519()[0].Ed25519PrivateKey.from_private_bytes(OTHER_SEED))
        self.assertTrue(signing.verify_bytes(data, good, [TEST_PUB]))                 # valid
        self.assertTrue(signing.verify_bytes(data, good.encode(), [TEST_PUB]))
        self.assertFalse(signing.verify_bytes(data, "", [TEST_PUB]))                  # missing
        self.assertFalse(signing.verify_bytes(data, other, [TEST_PUB]))               # wrong key
        self.assertTrue(signing.verify_bytes(data, other, [TEST_PUB, OTHER_PUB]))     # ... until it is trusted
        for at in (0, len(data) // 2, len(data) - 1):                                 # tampered byte
            t = bytearray(data)
            t[at] ^= 1
            self.assertFalse(signing.verify_bytes(bytes(t), good, [TEST_PUB]), at)
        self.assertFalse(signing.verify_bytes(data, good[:-2], [TEST_PUB]))
        self.assertFalse(signing.verify_bytes(data, publish.PLACEHOLDER, [TEST_PUB]))

    def test_real_trusted_keys_file(self):
        self.assertEqual(REAL_TRUSTED_KEYS(REPO), [COOPMODS_PUB, TAB_PUB])

    def test_dry_run_signs_and_the_sig_verifies(self):
        self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run"]), 0)
        with open(self.out, "rb") as f, open(self.out + ".sig", encoding="ascii") as g:
            data, sig = f.read(), g.read()
        self.assertRegex(sig, r"^[0-9a-f]{128}\n$")
        self.assertTrue(signing.verify_bytes(data, sig, [TEST_PUB]))
        self.assert_nothing_uploaded()

    def test_no_key_refused_and_nothing_uploaded(self):
        with self.key_env(os.path.join(self.tmp.name, "absent.key")):
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out]), 1)
        self.assert_nothing_uploaded()
        self.assertFalse(os.path.exists(self.out))

    def test_no_key_on_dry_run_warns_and_writes_no_sig(self):
        with open(self.out + ".sig", "w") as f:
            f.write("stale")
        with self.key_env(os.path.join(self.tmp.name, "absent.key")):
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run"]), 0)
        self.assertTrue(os.path.exists(self.out))
        self.assertFalse(os.path.exists(self.out + ".sig"))   # the stale one is gone, not left beside it

    def test_untrusted_key_refused_even_on_dry_run(self):
        other = write_key(os.path.join(self.tmp.name, "other.key"), OTHER_SEED)
        with self.key_env(other):
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run"]), 1)
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out]), 1)
        self.assert_nothing_uploaded()

    def test_bad_key_files_refused(self):
        short = write_key(os.path.join(self.tmp.name, "short.key"), TEST_SEED[:31])
        hexed = write_key(os.path.join(self.tmp.name, "hex.key"), TEST_SEED.hex().encode())
        for path in (short, hexed):
            with self.subTest(path=path), self.assertRaises(signing.SigningError):
                signing.load_private_key(path)
        if os.name != "nt":
            loose = write_key(os.path.join(self.tmp.name, "loose.key"), TEST_SEED, mode=0o644)
            with self.assertRaises(signing.SigningError):
                signing.load_private_key(loose)

    def test_key_path_env_override(self):
        with self.key_env("/somewhere/k"):
            self.assertEqual(signing.key_path(), "/somewhere/k")
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertTrue(signing.key_path().replace("\\", "/").endswith("/.config/coopmods/signing.key"))

    def test_default_key_path_signs_and_its_absence_names_the_path(self):
        """#52: the publish runs on magto-mini with the key at ~/.config/coopmods/signing.key and no
        COOPMODS_SIGNING_KEY. Without the file the refusal names that path and nothing goes up; with a (test) key
        put there, the same publish signs."""
        home = os.path.join(self.tmp.name, "home")
        default = os.path.join(home, ".config", "coopmods", "signing.key")
        env = {k: v for k, v in os.environ.items() if k != signing.KEY_ENV}
        env.update(HOME=home, USERPROFILE=home)   # expanduser reads HOME, or USERPROFILE on Windows
        with mock.patch.dict(os.environ, env, clear=True):
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out]), 1)
            self.assertIn(f"no signing key at {default}", err.getvalue())
            self.assert_nothing_uploaded()
            self.assertFalse(os.path.exists(self.out))
            os.makedirs(os.path.dirname(default), mode=0o700)
            write_key(default, TEST_SEED)
            self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out, "--dry-run"]), 0)
        with open(self.out, "rb") as f, open(self.out + ".sig", encoding="ascii") as g:
            self.assertTrue(signing.verify_bytes(f.read(), g.read(), [TEST_PUB]))
        self.assert_nothing_uploaded()

    def test_sig_not_routed_refused_before_upload(self):
        publish.fetch.side_effect = lambda url, timeout=20: (
            publish.PLACEHOLDER if url == publish.SIG_URL else self.server.fetch(url, timeout))
        self.assertEqual(publish.main(["--exe", self.exe, "--out", self.out]), 1)
        self.assert_nothing_uploaded()

    def test_signing_cli_sign_and_verify(self):
        f = os.path.join(self.tmp.name, "manifest.json")
        with open(f, "wb") as fh:
            fh.write(b'{"version": "76.0.0", "files": []}\n')
        self.assertEqual(signing.main(["sign", f]), 0)
        self.assertEqual(signing.main(["verify", f]), 0)
        with open(f, "ab") as fh:
            fh.write(b" ")
        self.assertEqual(signing.main(["verify", f]), 1)
        os.remove(f + ".sig")
        self.assertEqual(signing.main(["verify", f]), 1)



# ---- the dev channel (#26) --------------------------------------------------------------------------

# Written out from docs/SPEC.md "Dev channel" and site/README.md, not read from tools/publish.py.
DEV_REMOTE = "/opt/downloads/ffb-coop-site/dev"
DEV_GAMES_URL = "https://ffbcoop.com/dev/games.json"
# The launcher and manifest URLs are on ffbcoop.com (#74): a dev exe sends the dev password only to URLs starting
# with its login prefix, "https://ffbcoop.com/dev/" (src/channel.cpp kDev), and fetches a URL exactly as written.
DEV_LOGIN_PREFIX = "https://ffbcoop.com/dev/"
DEV_LAUNCHER_URL = "https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe"
DEV_MANIFEST_URL = "https://ffbcoop.com/dev/mewgenics/manifest.json"
# The same server under its old name (#35). It still answers, so the dev gate is checked there; no list we publish
# names it, and the dev password is never sent there (#74).
OLD_NAME = "coopmods.com"
OLD_DEV_GAMES_URL = "https://coopmods.com/dev/games.json"
OLD_DEV_LAUNCHER_URL = "https://coopmods.com/dev/launcher/FFB%20Co-op%20-%20dev.exe"
OLD_DEV_MANIFEST_URL = "https://coopmods.com/dev/mewgenics/manifest.json"


class DevServer(FakeServer):
    """FakeServer plus the two reads the dev publish does over ssh (`cat`, `test -f`), and https that answers
    401 to anything under /dev/ without a login, as the gate in site/README.md does. `gate` False is the gate
    not deployed: the placeholder answers instead."""

    def __init__(self):
        super().__init__()
        self.gate = True
        self.https = []
        # The reads (cat, test -f) fail as ssh does when it cannot connect: exit 255. Later commands still
        # work, as when only the first connection drops.
        self.ssh_down = False

    def run(self, cmd, check=True):
        shell = cmd[-1]
        if cmd[0] == "ssh" and self.ssh_down and shell.startswith(("cat ", "test -f ")):
            self.cmds.append(cmd)
            if check:
                raise publish.Refused("fake ssh failed")
            return mock.Mock(returncode=255, stdout="", stderr="ssh: connect to host: Connection timed out")
        if cmd[0] == "ssh" and shell.startswith("cat "):
            self.cmds.append(cmd)
            data = self.files.get(shell[len("cat "):].strip("'"))
            return mock.Mock(returncode=0 if data is not None else 1, stdout=(data or b"").decode(), stderr="")
        if cmd[0] == "ssh" and shell.startswith("test -f "):
            self.cmds.append(cmd)
            return mock.Mock(returncode=0 if shell[len("test -f "):].strip("'") in self.files else 1,
                             stdout="", stderr="")
        return super().run(cmd, check)

    def http_status(self, url, login=None, timeout=20):
        self.https.append(url)
        if url.startswith(("https://ffbcoop.com/dev/", "https://coopmods.com/dev/")) and not login:
            return (401, b"") if self.gate else (200, publish.PLACEHOLDER)
        raise AssertionError(f"unexpected https request {url} login={login!r}")


PUBLIC_FILES = {"/opt/downloads/ffb-coop-site/games.json": b'{"public": true}\n',
                "/opt/downloads/ffb-coop-site/games.json.sig": b"public sig\n",
                "/opt/downloads/ffb-coop-site/launcher/FFB Co-op.exe": b"public exe"}


class Dev(unittest.TestCase):
    """`publish.py --dev` against DevServer: what goes where, and what it refuses."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.exe = os.path.join(self.tmp.name, "FFB Co-op - dev.exe")
        self.data = fake_exe((1, 0, 1, 0))
        with open(self.exe, "wb") as f:
            f.write(self.data)
        self.pkg = os.path.join(self.tmp.name, "pkg")
        os.makedirs(self.pkg)
        self.pkg_files = {"mewcoop_loader.exe": b"loader", "mewcoop.dll": b"dev dll", "mewcoop_ui.swf": b"swf"}
        for name, data in self.pkg_files.items():
            with open(os.path.join(self.pkg, name), "wb") as f:
                f.write(data)
        self.out = os.path.join(self.tmp.name, "dev-out")
        self.server = DevServer()
        self.server.files.update(PUBLIC_FILES)
        self.patches = [mock.patch.object(publish, "run_gates"),
                        mock.patch.object(publish, "run", side_effect=self.server.run),
                        mock.patch.object(publish, "fetch", side_effect=AssertionError("dev publish used the public fetch")),
                        mock.patch.object(publish, "http_status", side_effect=self.server.http_status),
                        mock.patch.dict(os.environ, {}, clear=False)]
        for p in self.patches: p.start()
        os.environ.pop(publish.DEV_PASSWORD_ENV, None)

    def tearDown(self):
        for p in self.patches: p.stop()
        self.tmp.cleanup()

    def main(self, *extra, exe=True, package=True, real_games=False):
        argv = ["--dev", "--out", self.out]
        if not real_games and "--games-in" not in extra:
            # These tests are about Mewgenics' dev package and the dev launcher: the dev games list without the games
            # whose manifests live elsewhere (They Are Billions: tab.ffbcoop.com, read without a login; see
            # test_a_listed_manifest_off_the_dev_site_is_read_without_a_login).
            doc = load(publish.DEV_GAMES_IN)
            doc["games"] = [g for g in doc["games"] if g["id"] == "mewgenics"]
            games_in = os.path.join(self.tmp.name, "dev-games.json.in")
            with open(games_in, "w", encoding="utf-8") as f:
                json.dump(doc, f)
            argv += ["--games-in", games_in]
        if exe:
            argv += ["--exe", self.exe]
        if package:
            argv += ["--package", "mewgenics", self.pkg, "--package-version", "77.0.1", "--optional", "mewcoop_ui.swf"]
        return publish.main(argv + list(extra))

    def live_dev(self, version):
        launcher = {"version": version, "url": DEV_LAUNCHER_URL, "sha256": "0" * 64, "size": 1}
        doc = publish.build_games_json(load(publish.DEV_GAMES_IN), launcher=launcher,
                                       signed_as=publish.DEV_GAMES_SIGNED_AS)
        self.server.files[DEV_REMOTE + "/games.json"] = publish.dumps(doc).encode()
        return doc

    def test_constants_are_the_spec_urls(self):
        self.assertEqual(publish.DEV_REMOTE, DEV_REMOTE)
        self.assertEqual(publish.DEV_GAMES_URL, DEV_GAMES_URL)
        self.assertEqual(publish.DEV_LAUNCHER_URL, DEV_LAUNCHER_URL)
        self.assertEqual(publish.dev_manifest_url("mewgenics"), DEV_MANIFEST_URL)

    def test_checked_in_dev_games_in_is_valid_and_reads_the_dev_manifest(self):
        launcher = {"version": "1.0.1", "url": DEV_LAUNCHER_URL, "sha256": "0" * 64, "size": 1}
        doc = publish.build_games_json(load(publish.DEV_GAMES_IN), launcher=launcher)
        self.assertEqual([g["manifest"] for g in doc["games"]], [DEV_MANIFEST_URL, TAB_DEV_MANIFEST_URL])
        tab = [g for g in doc["games"] if g["id"] == "theyarebillions"][0]
        self.assertEqual(tab["steam_appid"], 644930)   # Martin on #44: "b — 644930 now"

    def test_full_publish_writes_only_under_dev(self):
        self.assertEqual(self.main(), 0)
        s = self.server
        for path in s.files:
            if path not in PUBLIC_FILES:
                self.assertTrue(path.startswith(DEV_REMOTE + "/"), path)
        for p, data in PUBLIC_FILES.items():
            self.assertEqual(s.files[p], data)   # no public file changed
        for c in s.cmds:
            if c[0] == "scp":
                self.assertTrue(c[-1].split(":", 1)[1].startswith(DEV_REMOTE + "/.upload-"), c)
            elif c[-1].startswith("mv -f "):
                src, dst = c[-1][len("mv -f "):].split(" ", 1)
                self.assertTrue(src.startswith(DEV_REMOTE + "/.upload-"), c)
                self.assertTrue(dst.startswith("'" + DEV_REMOTE + "/"), c)
            elif c[-1].startswith("mkdir -p "):
                for d in c[-1][len("mkdir -p "):].split("' '"):
                    self.assertTrue(d.strip("'").startswith(DEV_REMOTE + "/"), c)
        self.assertEqual([p for p in s.files if ".upload-" in p], [])

    def test_full_publish_files_signatures_and_order(self):
        self.assertEqual(self.main(), 0)
        f = self.server.files
        self.assertEqual(f[DEV_REMOTE + "/launcher/FFB Co-op - dev.exe"], self.data)
        games = json.loads(f[DEV_REMOTE + "/games.json"])
        self.assertEqual(games["launcher"], {"version": "1.0.1", "url": DEV_LAUNCHER_URL,
                                             "sha256": hashlib.sha256(self.data).hexdigest(), "size": len(self.data)})
        self.assertTrue(signing.verify_bytes(f[DEV_REMOTE + "/games.json"], f[DEV_REMOTE + "/games.json.sig"], [TEST_PUB]))
        manifest = json.loads(f[DEV_REMOTE + "/mewgenics/manifest.json"])
        self.assertTrue(signing.verify_bytes(f[DEV_REMOTE + "/mewgenics/manifest.json"],
                                             f[DEV_REMOTE + "/mewgenics/manifest.json.sig"], [TEST_PUB]))
        self.assertEqual(manifest["version"], "77.0.1")
        self.assertEqual(manifest["signed_as"], "mewgenics manifest")   # #23
        self.assertEqual(games["signed_as"], "dev games.json")
        self.assertEqual({e["name"]: (e["size"], e["sha256"], e["required"]) for e in manifest["files"]},
                         {n: (len(d), hashlib.sha256(d).hexdigest(), n != "mewcoop_ui.swf")
                          for n, d in self.pkg_files.items()})
        for name, data in self.pkg_files.items():
            self.assertEqual(f[DEV_REMOTE + "/mewgenics/" + name], data)
        s = self.server
        mv = lambda tail: s.index(lambda c: c[-1].startswith("mv -f ") and c[-1].endswith(tail + "'"))
        self.assertLess(mv("/launcher/FFB Co-op - dev.exe"), mv("/dev/games.json"))
        self.assertLess(mv("/mewgenics/mewcoop.dll"), mv("/mewgenics/manifest.json"))
        self.assertLess(mv("/mewgenics/manifest.json.sig"), mv("/mewgenics/manifest.json"))
        self.assertLess(mv("/mewgenics/manifest.json"), mv("/dev/games.json"))
        self.assertLess(mv("/dev/games.json.sig"), mv("/dev/games.json"))
        # the gate was checked before the first upload, and every published URL after
        first_scp = s.index(lambda c: c[0] == "scp")
        self.assertTrue(first_scp > 0 and s.https[0] == DEV_GAMES_URL)
        self.assertIn(DEV_MANIFEST_URL, s.https)
        self.assertIn(DEV_LAUNCHER_URL, s.https)
        # the no-login check covers the server's old name too, though no list names it (#74): the same folder
        for url in (OLD_DEV_GAMES_URL, OLD_DEV_GAMES_URL + ".sig", OLD_DEV_LAUNCHER_URL, OLD_DEV_MANIFEST_URL):
            self.assertIn(url, s.https)

    def with_password_server(self, stale=None):
        """http_status as the live gate with the dev password set: 401 without a login, and with it the server's
        games.json -- except under the name `stale`, which answers older bytes."""
        os.environ[publish.DEV_PASSWORD_ENV] = "pw"
        logged = []
        def answer(url, login=None, timeout=20):
            self.server.https.append(url)
            if not login:
                return self.server.http_status(url)
            logged.append(url)
            if url == DEV_GAMES_URL:
                if stale:
                    return 200, b'{"old": true}'
                return 200, self.server.files[DEV_REMOTE + "/games.json"]
            raise AssertionError(f"unexpected login request {url}")
        return answer, logged

    def test_read_back_with_the_password_on_ffbcoop_only(self):
        # #74: the password goes to ffbcoop.com/dev/ and nowhere else, here as in the dev exe -- never to the
        # server's old name (with_password_server fails on any other URL asked with the login).
        answer, logged = self.with_password_server()
        with mock.patch.object(publish, "http_status", side_effect=answer):
            self.assertEqual(self.main(), 0)
        self.assertEqual(logged, [DEV_GAMES_URL])

    def test_read_back_stale_refused(self):
        answer, _ = self.with_password_server(stale=True)
        with mock.patch.object(publish, "http_status", side_effect=answer):
            self.assertEqual(self.main(), 1)

    def test_every_dev_url_is_where_the_dev_exe_sends_the_password(self):
        # #74: a dev exe fetches a URL exactly as written and sends the password under its login prefix only, so a
        # launcher or manifest URL anywhere else answers it 401 (as 2.0.1 got on ffbcoop.com before #35's fix).
        self.assertEqual(self.main(), 0)
        games = json.loads(self.server.files[DEV_REMOTE + "/games.json"])
        urls = [games["launcher"]["url"]] + [g["manifest"] for g in games["games"]]
        for url in urls:
            self.assertTrue(url.startswith(DEV_LOGIN_PREFIX), url)

    def live_dev_before_74(self, version):
        """The live dev games.json as it was before #74: the launcher and Mewgenics' manifest under the server's old
        name. Written by hand: publish.py no longer builds such a file."""
        launcher = {"version": version, "url": OLD_DEV_LAUNCHER_URL, "sha256": "0" * 64, "size": 1}
        games = copy.deepcopy(load(publish.DEV_GAMES_IN)["games"])
        for g in games:
            if g["id"] == "mewgenics":
                g["manifest"] = OLD_DEV_MANIFEST_URL
        doc = {"schema": 1, "signed_as": "dev games.json", "launcher": launcher, "games": games}
        self.assertEqual(publish.validate_games_json(doc), [])
        self.server.files[DEV_REMOTE + "/games.json"] = publish.dumps(doc).encode()
        return doc

    def test_no_exe_moves_a_live_list_from_the_old_name_to_ffbcoop(self):
        # #74: the list that is live today names coopmods.com twice. --no-exe keeps the live dev exe (its version,
        # sha256 and size) and puts up the same list with both URLs on ffbcoop.com.
        live = self.live_dev_before_74("1.0.3")
        self.assertIn(OLD_NAME, self.server.files[DEV_REMOTE + "/games.json"].decode())
        self.assertEqual(self.main("--no-exe", exe=False), 0)
        text = self.server.files[DEV_REMOTE + "/games.json"].decode()
        games = json.loads(text)
        self.assertEqual(games["launcher"], dict(live["launcher"], url=DEV_LAUNCHER_URL))
        self.assertEqual([g["manifest"] for g in games["games"]], [DEV_MANIFEST_URL])
        self.assertNotIn(OLD_NAME, text.lower())
        self.assertNotIn(DEV_REMOTE + "/launcher/FFB Co-op - dev.exe", self.server.files)   # the exe was not touched

    def test_new_exe_over_a_live_list_from_the_old_name_accepted(self):
        # #74: the live comparison is of versions and bytes, never of URLs, so the change of name does not stop it.
        self.live_dev_before_74("1.0.0")
        self.assertEqual(self.main(), 0)
        self.assertNotIn(OLD_NAME, self.server.files[DEV_REMOTE + "/games.json"].decode().lower())

    def test_dev_launcher_url_not_under_the_login_prefix_refused(self):
        for url in (OLD_DEV_LAUNCHER_URL,                                              # the old name (#74)
                    "https://ffbcoop.com/launcher/FFB%20Co-op%20-%20dev.exe",          # the public folder
                    "https://www.ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe",
                    "https://mewgenics.ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe"):
            err = io.StringIO()
            with self.subTest(url=url), mock.patch.object(publish, "DEV_LAUNCHER_URL", url), \
                    contextlib.redirect_stderr(err):
                self.assertEqual(self.main(), 1)
                self.assertIn("REFUSED", err.getvalue())
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def dev_games_in(self, manifest):
        """A dev games list whose one game reads `manifest`; -> its path."""
        doc = load(publish.DEV_GAMES_IN)
        doc["games"] = [dict(g, manifest=manifest) for g in doc["games"] if g["id"] == "mewgenics"]
        path = os.path.join(self.tmp.name, "named-dev-games.json.in")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(doc, f)
        return path

    def test_dev_list_naming_the_old_name_refused(self):
        # #74: the manifest URL as it was until now, and the name in other letter cases and under other hosts.
        for url in (OLD_DEV_MANIFEST_URL, "https://CoopMods.COM/dev/mewgenics/manifest.json",
                    "https://mewgenics.coopmods.com/update/manifest.json", "https://www.coopmods.com/m/manifest.json"):
            for extra in ((), ("--dry-run",)):
                err = io.StringIO()
                with self.subTest(url=url, extra=extra), contextlib.redirect_stderr(err), \
                        mock.patch.object(publish, "fetch_live_dev_games", return_value=None):
                    self.assertEqual(self.main("--games-in", self.dev_games_in(url), *extra, package=False), 1)
                    self.assertIn("would name coopmods.com, the server's old name", err.getvalue())
                    self.assertFalse(os.path.exists(os.path.join(self.out, "games.json")))
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp" or c[-1].startswith("mv ")])

    def test_package_file_naming_the_old_name_refused(self):
        with open(os.path.join(self.pkg, "coopmods.com.txt"), "wb") as f:
            f.write(b"x")
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(self.main(), 1)
        self.assertIn("mewgenics's manifest would name coopmods.com", err.getvalue())
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_what_a_dev_publish_puts_up_does_not_name_the_old_name(self):
        # #74: every list a dev publish writes -- games.json and the package's manifest -- as it is on the server
        # afterwards, from the checked-in dev list with every game in it.
        tab = {"signed_as": "theyarebillions manifest", "version": "1", "files": []}
        with tempfile.TemporaryDirectory() as d:
            m = os.path.join(d, "manifest.json")
            with open(m, "w", encoding="utf-8") as f:
                json.dump(tab, f)
            signing.sign_file(m, signing.load_private_key())
            pages = {TAB_DEV_MANIFEST_URL: open(m, "rb").read(), TAB_DEV_MANIFEST_URL + ".sig": open(m + ".sig", "rb").read()}

        def answer(url, login=None, timeout=20):
            if url in pages:
                return 200, pages[url]
            return self.server.http_status(url, login, timeout)
        with mock.patch.object(publish, "http_status", side_effect=answer):
            self.assertEqual(self.main(real_games=True), 0)
        lists = [p for p in self.server.files if p.startswith(DEV_REMOTE + "/") and p.endswith(".json")]
        self.assertEqual(sorted(lists), [DEV_REMOTE + "/games.json", DEV_REMOTE + "/mewgenics/manifest.json"])
        for p in lists:
            self.assertNotIn(OLD_NAME, self.server.files[p].decode().lower(), p)
        self.assertEqual(len(json.loads(self.server.files[DEV_REMOTE + "/games.json"])["games"]), 2)

    def test_gate_not_up_refused_before_any_upload(self):
        self.server.gate = False
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp" or c[-1].startswith(("mv ", "mkdir "))])

    def test_release_exe_refused(self):
        with open(self.exe, "wb") as f:
            f.write(fake_exe((1, 0, 0, 0)))
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_dev_exe_refused_by_the_public_publish(self):
        out = os.path.join(self.tmp.name, "games.json")
        self.assertEqual(publish.main(["--exe", self.exe, "--out", out, "--dry-run"]), 1)

    def test_release_flag_with_dev_refused(self):
        self.assertEqual(self.main("--release", "1"), 1)
        self.assertEqual(self.server.cmds, [])

    def test_lower_or_same_version_different_bytes_than_live_dev_refused(self):
        self.live_dev("1.0.2")
        self.assertEqual(self.main(), 1)
        self.live_dev("1.0.1")   # same version, other bytes
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_ssh_down_is_not_an_empty_server(self):
        # A live 1.0.1 with other bytes would refuse this exe; an ssh that cannot connect must not hide it.
        self.live_dev("1.0.1")
        self.server.ssh_down = True
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])
        with self.assertRaises(publish.Refused):
            publish.remote_exists(DEV_REMOTE + "/mewgenics/manifest.json")

    def test_missing_file_is_none_and_present_file_is_read(self):
        self.assertIsNone(publish.fetch_live_dev_games())
        self.assertFalse(publish.remote_exists(DEV_REMOTE + "/mewgenics/manifest.json"))
        live = self.live_dev("1.0.3")
        self.assertEqual(publish.fetch_live_dev_games(), live)

    def test_newer_than_live_dev_accepted(self):
        self.live_dev("1.0.0")
        self.assertEqual(self.main(), 0)

    def test_dev_manifest_not_live_and_not_published_refused(self):
        self.assertEqual(self.main(package=False), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])
        self.server.files[DEV_REMOTE + "/mewgenics/manifest.json"] = b"{}"   # published earlier
        self.assertEqual(self.main(package=False), 0)

    def serve_dev_manifest(self, manifest):
        """FFB_DEV_PASSWORD set, and the live dev manifest (published earlier, not in this run) answered with its .sig
        to the dev login only, as the gate does (#23). -> the http_status patch and the URLs asked with the login."""
        os.environ[publish.DEV_PASSWORD_ENV] = "pw"
        data = json.dumps(manifest).encode()
        pages = {DEV_MANIFEST_URL: data,
                 DEV_MANIFEST_URL + ".sig": signing.sign_bytes(data, signing.load_trusted_key(REPO)).encode()}
        self.server.files[DEV_REMOTE + "/mewgenics/manifest.json"] = data
        logged = []

        def answer(url, login=None, timeout=20):
            self.server.https.append(url)
            if not login:
                return self.server.http_status(url)
            self.assertEqual(login, "dev:pw")
            logged.append(url)
            if url in pages:
                return 200, pages[url]
            if url == DEV_GAMES_URL:
                return 200, self.server.files[DEV_REMOTE + "/games.json"]
            raise AssertionError(f"unexpected login request {url}")
        return mock.patch.object(publish, "http_status", side_effect=answer), logged

    def test_a_listed_manifest_off_the_dev_site_is_read_without_a_login(self):
        # They Are Billions' dev manifest is on tab.ffbcoop.com, not under /dev/: it is read without the dev password,
        # and a dev launcher does not go out over one whose .sig no trusted key made.
        patch, _ = self.serve_dev_manifest({"signed_as": "mewgenics manifest", "version": "1", "files": []})
        dev_answer = patch.kwargs["side_effect"]
        tab = {TAB_DEV_MANIFEST_URL: json.dumps({"signed_as": "theyarebillions manifest", "version": "1", "files": []}).encode(),
               TAB_DEV_MANIFEST_URL + ".sig": b"0" * 128 + b"\n"}   # 128 hex digits, but no trusted key's signature
        read = []

        def answer(url, login=None, timeout=20):
            if url in tab:
                read.append((url, login))
                return 200, tab[url]
            return dev_answer(url, login, timeout)
        err = io.StringIO()
        with mock.patch.object(publish, "http_status", side_effect=answer), contextlib.redirect_stderr(err):
            self.assertEqual(self.main(package=False, real_games=True), 1)
        self.assertEqual(read, [(TAB_DEV_MANIFEST_URL, None), (TAB_DEV_MANIFEST_URL + ".sig", None)])
        self.assertIn("theyarebillions: " + TAB_DEV_MANIFEST_URL, err.getvalue())
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_live_dev_manifest_with_its_name_passes(self):
        patch, logged = self.serve_dev_manifest({"signed_as": "mewgenics manifest", "version": "1", "files": []})
        with patch:
            self.assertEqual(self.main(package=False), 0)
        self.assertIn(DEV_MANIFEST_URL + ".sig", logged)   # read with the dev password, and checked

    def test_live_dev_manifest_without_its_name_refused(self):
        # #23 review, finding 3: a dev exe from #23 on would refuse it, so no dev launcher goes out over it.
        for manifest in ({"version": "1", "files": []}, {"signed_as": "tab manifest", "version": "1", "files": []}):
            with self.subTest(manifest=manifest):
                self.server.cmds.clear()
                patch, _ = self.serve_dev_manifest(manifest)
                err = io.StringIO()
                with patch, contextlib.redirect_stderr(err):
                    self.assertEqual(self.main(package=False), 1)
                self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])
                self.assertIn("mewgenics: " + DEV_MANIFEST_URL, err.getvalue())

    def test_live_dev_manifest_without_its_name_only_warns_on_a_dry_run(self):
        patch, _ = self.serve_dev_manifest({"version": "1", "files": []})
        out = io.StringIO()
        with patch, contextlib.redirect_stdout(out):
            self.assertEqual(self.main("--dry-run", package=False), 0)
        self.assertIn('mewgenics: ' + DEV_MANIFEST_URL + ' says "signed_as": null', out.getvalue())

    def test_live_dev_manifest_unchecked_without_the_password_warns(self):
        self.server.files[DEV_REMOTE + "/mewgenics/manifest.json"] = b"{}"   # published earlier, no name
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(self.main(package=False), 0)
        self.assertIn(f"{publish.DEV_PASSWORD_ENV} not set: not checked", out.getvalue())
        self.assertIn(DEV_MANIFEST_URL, out.getvalue())

    def test_dev_manifest_published_in_this_run_is_not_read(self):
        patch, logged = self.serve_dev_manifest({"version": "1", "files": []})   # the old one, without a name
        with patch:
            self.assertEqual(self.main(), 0)   # --package mewgenics writes the new one, with its name
        self.assertNotIn(DEV_MANIFEST_URL, logged)

    def test_no_exe_keeps_the_live_launcher(self):
        live = self.live_dev("1.0.3")
        self.assertEqual(self.main("--no-exe", exe=False), 0)
        f = self.server.files
        self.assertNotIn(DEV_REMOTE + "/launcher/FFB Co-op - dev.exe", f)
        self.assertEqual(json.loads(f[DEV_REMOTE + "/games.json"])["launcher"], live["launcher"])

    def test_no_exe_without_live_refused(self):
        self.assertEqual(self.main("--no-exe", exe=False), 1)

    def test_no_exe_alone_puts_up_a_changed_games_list(self):
        # #74: the dev list changes (its URLs move to ffbcoop.com) while the dev exe and the packages stay as they
        # are. --no-exe alone uploads the new games.json and its .sig, and nothing else.
        live = self.live_dev_before_74("1.0.3")
        self.server.files[DEV_REMOTE + "/mewgenics/manifest.json"] = b"{}"   # live; not read without the password
        before = dict(self.server.files)
        self.assertEqual(self.main("--no-exe", exe=False, package=False), 0)
        f = self.server.files
        games = json.loads(f[DEV_REMOTE + "/games.json"])
        self.assertEqual(games["launcher"], dict(live["launcher"], url=DEV_LAUNCHER_URL))
        self.assertEqual([g["manifest"] for g in games["games"]], [DEV_MANIFEST_URL])
        self.assertNotIn(OLD_NAME, f[DEV_REMOTE + "/games.json"].decode().lower())
        self.assertTrue(signing.verify_bytes(f[DEV_REMOTE + "/games.json"], f[DEV_REMOTE + "/games.json.sig"], [TEST_PUB]))
        changed = sorted(p for p in f if f[p] != before.get(p))
        self.assertEqual(changed, [DEV_REMOTE + "/games.json", DEV_REMOTE + "/games.json.sig"])
        self.assertEqual(len([c for c in self.server.cmds if c[0] == "scp"]), 2)
        s = self.server
        mv = lambda tail: s.index(lambda c: c[-1].startswith("mv -f ") and c[-1].endswith(tail + "'"))
        self.assertLess(mv("/dev/games.json.sig"), mv("/dev/games.json"))
        # the gate was checked first, and afterwards both names of the server without a login
        self.assertEqual(s.https[0], DEV_GAMES_URL)
        self.assertIn(OLD_DEV_GAMES_URL, s.https)

    def test_no_exe_alone_with_nothing_changed_refused(self):
        self.live_dev("1.0.3")   # the live list is what the checked-in list builds: all games, as real_games gives
        self.server.files[DEV_REMOTE + "/mewgenics/manifest.json"] = b"{}"
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(self.main("--no-exe", exe=False, package=False, real_games=True), 1)
        self.assertIn("nothing to publish", err.getvalue())
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp" or c[-1].startswith("mv ")])

    def test_no_exe_alone_refused_while_a_listed_dev_manifest_is_not_live(self):
        self.live_dev_before_74("1.0.3")   # and no mewgenics/manifest.json on the server
        self.assertEqual(self.main("--no-exe", exe=False, package=False), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_package_for_a_public_manifest_refused(self):
        games_in = os.path.join(self.tmp.name, "dev-games.json.in")
        with open(games_in, "w") as f:
            json.dump(GAMES_IN, f)   # mewgenics reads the public manifest
        self.assertEqual(self.main("--games-in", games_in), 1)

    def test_package_without_its_launcher_refused(self):
        os.remove(os.path.join(self.pkg, "mewcoop_loader.exe"))
        self.assertEqual(self.main(), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_package_with_its_launcher_optional_refused(self):
        self.assertEqual(self.main("--optional", "mewcoop_loader.exe"), 1)
        self.assertFalse([c for c in self.server.cmds if c[0] == "scp"])

    def test_bad_package_folders_refused(self):
        with self.assertRaises(publish.Refused):
            publish.build_package_manifest("mewgenics", os.path.join(self.tmp.name, "nope"), "77.0.1")
        empty = os.path.join(self.tmp.name, "empty")
        os.makedirs(empty)
        with self.assertRaises(publish.Refused):
            publish.build_package_manifest("mewgenics", empty, "77.0.1")
        with self.assertRaises(publish.Refused):
            publish.build_package_manifest("mewgenics", self.pkg, "seventy")
        with self.assertRaises(publish.Refused):
            publish.build_package_manifest("mewgenics", self.pkg, "77.0.1", optional=("absent.dll",))
        for bad in ("CON.dll", "manifest.json", "x.sig"):
            d = os.path.join(self.tmp.name, "bad-" + bad)
            os.makedirs(d)
            with open(os.path.join(d, bad), "wb") as f:
                f.write(b"x")
            with self.subTest(name=bad), self.assertRaises(publish.Refused):
                publish.build_package_manifest("mewgenics", d, "77.0.1")

    def test_dev_put_never_leaves_the_dev_folder(self):
        for name in ("../games.json", "/games.json", "..", "a/b/c", "launcher/../../games.json", "",
                     "launcher/", "x/CON"):
            with self.subTest(name=name), self.assertRaises(publish.Refused):
                publish.dev_put(self.exe, name, "0" * 64)
        self.assertEqual(self.server.cmds, [])

    def test_public_games_json_pointing_at_dev_refused(self):
        doc = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((1, 0, 0, 0)))
        publish.check_no_dev_urls(doc)   # the real list passes
        doc["games"][0]["manifest"] = DEV_MANIFEST_URL
        with self.assertRaises(publish.Refused):
            publish.check_no_dev_urls(doc)

    def test_public_games_json_pointing_at_dev_on_the_old_name_refused(self):
        # #35: coopmods.com/dev/ is the same folder under the server's old name. #74: no list names that name at all,
        # so the public list is refused when it is built, before the dev-channel check is reached.
        games_in = copy.deepcopy(GAMES_IN)
        games_in["games"][0]["manifest"] = OLD_DEV_MANIFEST_URL
        with self.assertRaises(publish.Refused) as r:
            publish.build_games_json(games_in, fake_exe((1, 0, 0, 0)))
        self.assertIn("would name coopmods.com", str(r.exception))
        doc = publish.build_games_json(copy.deepcopy(GAMES_IN), fake_exe((1, 0, 0, 0)))
        doc["games"][0]["manifest"] = "https://ffbcoop.com/dev/x/manifest.json"
        with self.assertRaises(publish.Refused):
            publish.check_no_dev_urls(doc)

    def test_public_urls_are_on_ffbcoop(self):
        # #35, from the issue: the games.json publish.py writes names ffbcoop.com for the launcher.
        self.assertEqual(publish.LAUNCHER_URL, "https://ffbcoop.com/launcher/FFB%20Co-op.exe")
        self.assertEqual(publish.GAMES_URL, "https://ffbcoop.com/games.json")
        games_in = load(os.path.join(REPO, "site", "games.json.in"))
        self.assertEqual([g["manifest"] for g in games_in["games"]],
                         ["https://mewgenics.ffbcoop.com/update/manifest.json", TAB_MANIFEST_URL])   # #67: both games

    def test_public_they_are_billions_entry_is_the_dev_entry_but_for_the_manifest(self):
        # #67, Done bullet 1: exe, steam_appid 644930 and launcher as in the dev entry, the public manifest address.
        def tab(path):
            return [g for g in load(path)["games"] if g["id"] == "theyarebillions"]
        self.assertEqual(tab(publish.GAMES_IN), [{
            "id": "theyarebillions", "name": "They Are Billions", "exe": "TheyAreBillions.exe",
            "steam_appid": 644930, "manifest": TAB_MANIFEST_URL, "launcher": "FfbTab.Launcher.exe"}])
        self.assertEqual(tab(publish.DEV_GAMES_IN), [dict(tab(publish.GAMES_IN)[0], manifest=TAB_DEV_MANIFEST_URL)])

    def test_dev_flags_without_dev_refused(self):
        for extra in (["--no-exe"], ["--package", "mewgenics", self.pkg], ["--package-version", "1"],
                      ["--optional", "x"]):
            with self.subTest(extra=extra):
                self.assertEqual(publish.main(["--exe", self.exe, "--dry-run"] + extra), 1)

    def test_dry_run_writes_and_uploads_nothing(self):
        self.server.run = mock.Mock(side_effect=AssertionError("dry run touched the server"))
        publish.run.side_effect = self.server.run
        with mock.patch.object(publish, "fetch_live_dev_games", return_value=None):
            self.assertEqual(self.main("--dry-run"), 0)
        self.assertTrue(os.path.exists(os.path.join(self.out, "games.json")))
        self.assertTrue(os.path.exists(os.path.join(self.out, "mewgenics", "manifest.json.sig")))


class HttpStatusRedirect(unittest.TestCase):
    """http_status with a login never follows a redirect, so the password never reaches the place it points (#26
    review round 2, Minor 1). Two real local HTTP servers: `first` answers 302 to `second`, which records every
    request it gets."""

    def setUp(self):
        import http.server, threading
        seen = self.seen = []

        class Second(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                seen.append(self.headers.get("Authorization"))
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"second")

            def log_message(self, *args):
                pass

        self.second = http.server.HTTPServer(("127.0.0.1", 0), Second)
        target = f"http://127.0.0.1:{self.second.server_port}/games.json"

        class First(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(302)
                self.send_header("Location", target)
                self.end_headers()

            def log_message(self, *args):
                pass

        self.first = http.server.HTTPServer(("127.0.0.1", 0), First)
        self.url = f"http://127.0.0.1:{self.first.server_port}/dev/games.json"
        for srv in (self.first, self.second):
            threading.Thread(target=srv.serve_forever, daemon=True).start()

    def tearDown(self):
        for srv in (self.first, self.second):
            srv.shutdown()
            srv.server_close()

    def test_login_never_follows_a_redirect(self):
        code, body = publish.http_status(self.url, login="dev:x")
        self.assertEqual(code, 302)
        self.assertEqual(body, b"")
        self.assertEqual(self.seen, [])   # the second host never saw a request, let alone the header

    def test_no_login_still_follows(self):
        code, body = publish.http_status(self.url)
        self.assertEqual((code, body), (200, b"second"))
        self.assertEqual(self.seen, [None])

    def test_read_back_refuses_a_redirect(self):
        with mock.patch.dict(os.environ, {publish.DEV_PASSWORD_ENV: "x"}), \
                mock.patch.object(publish, "DEV_GAMES_URL", self.url), \
                mock.patch.object(publish, "http_status", side_effect=lambda url, login=None, timeout=20:
                                  (401, b"") if login is None else self.real(url, login=login)):
            with self.assertRaises(publish.Refused):
                publish.verify_dev_live([], "{}")
        self.assertEqual(self.seen, [])

    real = staticmethod(publish.http_status)


if __name__ == "__main__":
    unittest.main()
