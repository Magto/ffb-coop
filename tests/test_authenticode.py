"""Unit tests for tools/authenticode.py (#71): what it accepts and refuses, and that signing leaves no exe behind when it
stops and shows the client secret and the token to nobody. No network, no real account, no Java: the login and jsign are
stand-ins, the exes and certificates are tests/authenticode_test_exe.py's. Two files are from real tools, so the format
is not only our own reading of it: tests/data/signed_by_jsign.exe (the made-up exe, signed by jsign 7.7 with a throwaway
certificate and time stamp) and tests/data/gh_2.108.0_signature.der (the signature of GitHub's gh.exe 2.108.0, which
Artifact Signing made and Microsoft stamped).

    python -m unittest discover -s tests -p "test_*.py"
"""
import contextlib, datetime, hashlib, http.client, io, json, os, shutil, stat, subprocess, sys, tempfile, unittest, urllib.error, urllib.parse
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(os.path.dirname(HERE), "tools"), HERE]
import authenticode as ac  # noqa: E402
import authenticode_test_exe as made  # noqa: E402

DATA = os.path.join(HERE, "data")
SECRET, TOKEN = "s3cret~of.the-client", "t0ken.of.an-hour"
CONFIG = {"client_id": "client-id-1", "tenant_id": "tenant-id-1", "endpoint": "https://weu.codesigning.azure.net/",
          "account": "account-1", "certificate_profile": "profile-1"}


def setUpModule():
    global S
    S = made.Service()


def read(name):
    with open(os.path.join(DATA, name), "rb") as f:
        return f.read()


class Case(unittest.TestCase):
    def setUp(self):
        self.patch(ac, "trusted_root", lambda: S.root.certificate)
        self.patch(ac, "EXPECTED_PUBLISHER", made.PUBLISHER_ID)

    def patch(self, thing, name, value):
        p = mock.patch.object(thing, name, value)
        p.start()
        self.addCleanup(p.stop)

    def refused(self, data, why, **kw):
        with self.assertRaises(ac.Refused) as e:
            ac.check(data, **kw)
        self.assertIn(why, str(e.exception))


class Check(Case):
    def test_a_good_signature(self):
        found = ac.check(S.sign(made.exe()))
        self.assertEqual(found, ("Test publisher", [made.PUBLISHER_ID], made.NOW, hashlib.sha256(made.exe()).hexdigest()))

    def test_unsigned(self):
        self.refused(made.exe(), "not signed")

    def test_not_an_exe(self):
        for data in (b"", b"MZ", b"hello" * 100, made.exe()[:150]):
            with self.subTest(data=data[:8], n=len(data)):
                self.refused(data, "exe")

    def test_changed_after_signing(self):
        good = S.sign(made.exe())
        ac.check(good)
        for at in (2, 400, 1000, 1023):
            with self.subTest(at=at):
                self.refused(good[:at] + bytes([good[at] ^ 1]) + good[at + 1:], "changed after it was signed")
        self.refused(good + b"more", "changed after it was signed")
        self.refused(good[:-8], "changed after it was signed")

    def test_changed_and_its_digest_in_the_signature_too(self):
        good = S.sign(made.exe())
        bad = good[:400] + b"!" + good[401:]
        bad = bad.replace(made.covered(good), made.covered(bad))
        self.assertIn(made.covered(bad), bad)
        self.refused(bad, "the signed content was changed")

    def test_the_checksum_is_not_signed(self):
        # Windows leaves it out of what is signed, so another value is no change (and unsigned_bytes takes it off).
        good = bytearray(S.sign(made.exe()))
        good[made.CHECKSUM] ^= 1
        self.assertEqual(ac.check(bytes(good)).unsigned_sha256, hashlib.sha256(made.exe()).hexdigest())

    def test_a_spoiled_signature(self):
        self.refused(S.sign(made.exe(), spoil=True), "signature is not valid")

    def test_a_signature_of_another_shape(self):
        for how, why in (({"after": b"more"}, "something follows it"), ({"header": (0x100, 2)}, "an unknown kind"),
                         ({"header": (0x200, 1)}, "an unknown kind"), ({"kind": "1.2.840.113549.1.7.1"}, "signed data of another kind"),
                         ({"says": "1.2.840.113549.1.7.1"}, "is of another kind of content"), ({"signers": 2}, "2 signers")):
            with self.subTest(how=how):
                self.refused(S.sign(made.exe(), **how), why)

    def test_the_root_had_expired(self):
        self.patch(S, "root", made.Party("Test root", ca=True, days=9))
        ca = made.Party("Test authority", S.root, ca=True, days=90)
        self.patch(S, "ca", ca)
        self.patch(S, "stamper", made.Party("Test stamper", ca, usages=[made.TIME_STAMPING], days=90))
        exe = lambda day: S.sign(made.exe(), publisher=S.new_publisher(days=90), when=made.NOW + datetime.timedelta(days=day))
        ac.check(exe(1))
        self.refused(exe(20), "not Microsoft's")

    def test_no_time_stamp(self):
        self.refused(S.sign(made.exe(), stamp=False), "no time stamp")

    def test_a_time_stamp_that_does_not_count(self):
        other = made.Service()
        self.refused(S.sign(made.exe(), stamped_value=b"another signature"), "it is another signature's")
        self.refused(S.sign(made.exe(), stamper=other.stamper), "not Microsoft's")
        self.refused(S.sign(made.exe(), stamper=S.publisher), "not Microsoft's")   # a certificate for signing programs

    def test_signed_outside_the_certificates_three_days(self):
        # The stamp's time decides, not today's: that is what keeps a signature valid when the certificate has expired.
        ac.check(S.sign(made.exe(), when=made.NOW + datetime.timedelta(days=1)))
        self.refused(S.sign(made.exe(), when=made.NOW + datetime.timedelta(days=9)), "Microsoft's root")
        old = S.new_publisher(start=made.NOW - datetime.timedelta(days=90))
        ac.check(S.sign(made.exe(), publisher=old, when=made.NOW - datetime.timedelta(days=89)))
        self.refused(S.sign(made.exe(), publisher=old), "Microsoft's root")

    def test_a_certificate_from_somewhere_else(self):
        # It names our publisher and carries its id, but no authority below Microsoft's root gave it out.
        self.refused(S.sign(made.exe(), publisher=S.new_publisher(issuer=made.Service().ca)), "Microsoft's root")
        # Nor may a certificate that is no authority give one out, though it leads to the root itself.
        self.refused(S.sign(made.exe(), publisher=S.new_publisher(issuer=S.stamper), between=[S.stamper]), "Microsoft's root")
        ca = made.Party("Test authority 2", S.ca, ca=True)
        ac.check(S.sign(made.exe(), publisher=S.new_publisher(issuer=ca), between=[ca]))
        self.refused(S.sign(made.exe(), publisher=S.new_publisher(usages=[made.PUBLISHER_ID])), "Microsoft's root")

    def test_another_publisher(self):
        them = S.sign(made.exe(), publisher=S.new_publisher("Somebody else", usages=[
            made.CODE_SIGNING, "1.3.6.1.4.1.311.97.1.0", "1.3.6.1.4.1.311.97.55.66"]))
        self.refused(them, "another publisher: Somebody else, id 1.3.6.1.4.1.311.97.55.66")
        same_name = S.sign(made.exe(), publisher=S.new_publisher(usages=[made.CODE_SIGNING]))
        self.refused(same_name, "another publisher: Test publisher, id none")
        self.assertEqual(ac.check(them, any_publisher=True).publisher, "Somebody else")

    def test_nobody_passes_while_the_publisher_is_not_set(self):
        for unset in (None, ""):
            self.patch(ac, "EXPECTED_PUBLISHER", unset)
            self.refused(S.sign(made.exe()), "EXPECTED_PUBLISHER in tools/authenticode.py is not set")

    def test_the_file_under_the_signature(self):
        self.assertEqual(ac.unsigned_bytes(S.sign(made.exe())), made.exe())
        self.assertEqual(ac.unsigned_bytes(made.exe()), made.exe())


class RealTools(Case):
    def test_an_exe_signed_by_jsign(self):
        from cryptography import x509
        root = x509.load_pem_x509_certificate(read("jsign_test_root.pem"))
        self.patch(ac, "trusted_root", lambda: root)
        data = read("signed_by_jsign.exe")
        found = ac.check(data)
        self.assertEqual((found.publisher, found.ids), ("FFB test publisher", [made.PUBLISHER_ID]))
        self.assertEqual(ac.unsigned_bytes(data), made.exe())
        self.refused(data[:500] + b"!" + data[501:], "changed after it was signed")

    def test_a_signature_by_artifact_signing(self):
        # With the real root: Microsoft's certificates, its publisher id and its time stamp are as the tool expects.
        from cryptography.hazmat.primitives import hashes
        with mock.patch.object(ac, "trusted_root", REAL_ROOT):
            self.assertEqual(ac.trusted_root().fingerprint(hashes.SHA256()).hex(),
                             "5367f20c7ade0e2bca790915056d086b720c33c1fa2a2661acf787e3292e1270")
            s = ac.read_signed_data(ac.der(read("gh_2.108.0_signature.der")), ac.OID_INDIRECT_DATA)
            when = ac.stamp_time(s)
            self.assertEqual(when, datetime.datetime(2026, 12, 16, 20, 42, 23, tzinfo=datetime.timezone.utc))
            self.assertTrue(ac.trusted_at(s.signer, s.certificates, when))
            self.assertFalse(ac.trusted_at(s.signer, s.certificates, when + datetime.timedelta(days=4)))
        self.assertIn("GitHub, Inc.", s.signer.subject.rfc4514_string().replace("\\", ""))
        self.assertIn("1.3.6.1.4.1.311.97.335068538.954251622.774763419.164527060", ac.usages(s.signer))


REAL_ROOT = ac.trusted_root


@unittest.skipIf(os.name == "nt", "signing runs on magto-mini; the stand-in for Java is a shell script")
class Sign(Case):
    def setUp(self):
        super().setUp()
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name
        self.source, self.dest = self.path("unsigned", "FFB Co-op.exe"), self.path("Release", "FFB Co-op.exe")
        self.write(self.source, made.exe())
        self.write(self.dest, b"an exe from an earlier build")
        self.patch(ac, "UNSIGNED_DIR", self.path("unsigned"))
        self.patch(ac, "RELEASE_DIR", self.path("Release"))
        self.config = self.write(self.path("azure-signing.json"), json.dumps(CONFIG).encode())
        os.chmod(self.config, 0o600)
        self.patch(ac, "CONFIG", self.config)
        jar = self.write(self.path("jsign.jar"), b"jar")
        self.patch(ac, "JSIGN", jar)
        self.patch(ac, "JSIGN_SHA256", hashlib.sha256(b"jar").hexdigest())
        # Java: keeps its command line and environment, and puts the file "signed" in the exe's place.
        self.write(self.path("signed"), S.sign(made.exe()))
        self.java('cp "$here/signed" "$last"')
        self.patch(ac, "JAVA", self.path("java"))
        self.logins = []
        self.answer = json.dumps({"access_token": TOKEN}).encode()
        self.patch(ac.urllib.request, "urlopen", self.urlopen)
        env = mock.patch.dict(os.environ, {ac.SECRET_ENV: SECRET})
        env.start()
        self.addCleanup(env.stop)

    def path(self, *names):
        return os.path.join(self.tmp, *names)

    def write(self, path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def java(self, does):
        text = f'#!/bin/sh\nhere="{self.tmp}"\nprintf "%s\\n" "$@" > "$here/argv"\nenv > "$here/env"\nfor last; do :; done\n{does}\n'
        os.chmod(self.write(self.path("java"), text.encode()), stat.S_IRWXU)

    def urlopen(self, request, timeout=None):
        self.logins.append(request)
        if isinstance(self.answer, Exception):
            raise self.answer
        return contextlib.closing(io.BytesIO(self.answer))

    def run_sign(self, *args):
        """-> (exit code, all output). Whatever happened, the output holds no secret and no scratch folder is left."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = ac.main(["sign", *args])
        for hidden in (SECRET, TOKEN, *CONFIG.values()):
            self.assertNotIn(hidden, out.getvalue())
        self.assertEqual([n for n in os.listdir(self.path("Release")) if n.startswith(".")], [])
        return rc, out.getvalue()

    def stops(self, why, *args):
        """Signing refuses, says why, and the exe of an earlier build is gone too."""
        self.write(self.dest, b"an exe from an earlier build")
        rc, out = self.run_sign(*args)
        self.assertEqual(rc, 1)
        self.assertIn(why, out)
        self.assertEqual(os.listdir(self.path("Release")), [])

    def test_signs_the_built_exe(self):
        rc, out = self.run_sign()
        self.assertEqual(rc, 0, out)
        with open(self.dest, "rb") as f:
            data = f.read()
        self.assertEqual(ac.unsigned_bytes(data), made.exe())
        self.assertIn(hashlib.sha256(data).hexdigest(), out)
        self.assertIn("unsigned sha256 " + hashlib.sha256(made.exe()).hexdigest(), out)
        with open(self.source, "rb") as f:
            self.assertEqual(f.read(), made.exe())

    def test_signs_the_dev_exe(self):
        self.write(self.path("unsigned", "FFB Co-op - dev.exe"), made.exe((6, 0, 1, 0)))
        self.write(self.path("signed"), S.sign(made.exe((6, 0, 1, 0))))
        self.assertEqual(self.run_sign("--dev")[0], 0)
        self.assertEqual(sorted(os.listdir(self.path("Release"))), ["FFB Co-op - dev.exe", "FFB Co-op.exe"])

    def test_who_sees_the_secret_and_the_token(self):
        self.assertEqual(self.run_sign()[0], 0)
        login, = self.logins
        self.assertEqual(login.full_url, "https://login.microsoftonline.com/tenant-id-1/oauth2/v2.0/token")
        self.assertEqual(urllib.parse.parse_qs(login.data.decode()), {
            "grant_type": ["client_credentials"], "client_id": ["client-id-1"], "client_secret": [SECRET],
            "scope": ["https://codesigning.azure.net/.default"]})
        with open(self.path("argv")) as f:
            argv = f.read().split("\n")
        with open(self.path("env")) as f:
            env = f.read()
        self.assertIn("env:" + ac.TOKEN_ENV, argv)
        self.assertNotIn(TOKEN, "\n".join(argv))
        self.assertNotIn(SECRET, "\n".join(argv))
        self.assertIn(f"{ac.TOKEN_ENV}={TOKEN}\n", env)
        self.assertNotIn(SECRET, env)
        for option, value in (("--storetype", "TRUSTEDSIGNING"), ("--keystore", "https://weu.codesigning.azure.net"),
                              ("--alias", "account-1/profile-1"), ("--tsaurl", "http://timestamp.acs.microsoft.com"),
                              ("--tsmode", "RFC3161"), ("--alg", "SHA-256")):
            self.assertEqual(argv[argv.index(option) + 1], value)

    def test_no_secret(self):
        for value in ("", "  "):
            with mock.patch.dict(os.environ, {ac.SECRET_ENV: value}):
                self.stops("no client secret")
        with mock.patch.dict(os.environ):
            del os.environ[ac.SECRET_ENV]
            self.stops("no client secret")
        self.assertEqual(self.logins, [])

    def test_the_login_is_refused(self):
        says = json.dumps({"error": "invalid_client", "error_description":
                           f"AADSTS7000215: Invalid client secret for app 'client-id-1' in tenant-id-1: {SECRET}"}).encode()
        self.answer = urllib.error.HTTPError("https://x", 401, "Unauthorized", {}, io.BytesIO(says))
        self.stops("HTTP 401, AADSTS7000215): the client secret is wrong")
        for answer in (urllib.error.URLError("down"), b"not json", b"{}", b"[]", b'{"access_token": ""}'):
            self.answer = answer
            self.stops("no access token")
        self.assertFalse(os.path.exists(self.path("argv")))

    def test_the_logins_answer_is_cut_off(self):
        class CutOff(io.BytesIO):
            def read(self, *_):
                raise http.client.IncompleteRead(b'{"access_')
        with mock.patch.object(ac.urllib.request, "urlopen", lambda *a, **k: contextlib.closing(CutOff())):
            self.stops("no access token from Microsoft's login: IncompleteRead")
        self.answer = urllib.error.HTTPError("https://x", 503, "Unavailable", {}, CutOff())
        self.stops("HTTP 503, no code")

    def test_the_service_refuses(self):
        self.java(f'echo "jsign: 403 - Forbidden: account-1/profile-1 ${ac.TOKEN_ENV}"; exit 1')
        self.stops("jsign exit 1")
        self.assertIn("403 - Forbidden: [hidden]/[hidden] [hidden]", self.run_sign()[1])

    def test_jsign_never_ends(self):
        self.patch(ac, "JSIGN_TIMEOUT_S", 0.5)
        self.java("exec sleep 30")
        self.stops("did not finish")

    def test_a_result_that_is_not_the_signed_build(self):
        self.java("exit 0")
        self.stops("not signed")
        for data, why in ((S.sign(made.exe(), stamp=False), "no time stamp"),
                          (S.sign(made.exe(), publisher=S.new_publisher(usages=[made.CODE_SIGNING])), "another publisher"),
                          (S.sign(made.exe((5, 0, 0, 0))), "changed more than the signature")):
            self.write(self.path("signed"), data)
            self.java('cp "$here/signed" "$last"')
            self.stops(why)

    def test_a_source_that_cannot_be_signed(self):
        self.write(self.source, S.sign(made.exe()))
        self.stops("signed already")
        checksum = bytearray(made.exe())
        checksum[made.CHECKSUM] = 1
        for data in (made.exe() + b"x", bytes(checksum)):
            self.write(self.source, data)
            self.stops("could not be taken off again")
        os.remove(self.source)
        self.stops("build it first")
        self.assertEqual(self.logins, [])

    def test_the_account_file(self):
        for change, why in (({"endpoint": "https://weu.codesigning.azure.net.example.com"}, "the endpoint"),
                            ({"endpoint": "http://weu.codesigning.azure.net"}, "the endpoint"), ({"account": ""}, "lacks account")):
            self.write(self.config, json.dumps(dict(CONFIG, **change)).encode())
            self.stops(why)
        self.write(self.config, b"{")
        self.stops("could not be read")
        self.write(self.config, json.dumps(CONFIG).encode())
        os.chmod(self.config, 0o644)
        self.stops("chmod 600")
        self.assertEqual(self.logins, [])

    def test_another_jsign_never_gets_the_token(self):
        self.write(ac.JSIGN, b"another jar")
        self.stops("its sha256 is another")
        self.assertFalse(os.path.exists(self.path("argv")))

    def test_the_publisher_is_not_set_yet(self):
        self.patch(ac, "EXPECTED_PUBLISHER", None)
        self.stops("run `sign --test IN OUT` once")
        self.assertEqual(self.logins, [])
        out_exe = self.path("test", "out.exe")
        rc, out = self.run_sign("--test", self.source, out_exe)
        self.assertEqual(rc, 0, out)
        self.assertIn(f"signed by Test publisher, id {made.PUBLISHER_ID}", out)
        self.assertTrue(os.path.exists(out_exe))

    def test_a_test_never_signs_into_the_publish_folder(self):
        with open(self.dest, "rb") as f:
            before = f.read()
        rc, out = self.run_sign("--test", self.source, self.dest)
        self.assertEqual((rc, "where a publish takes its exe" in out), (1, True))
        with open(self.dest, "rb") as f:
            self.assertEqual(f.read(), before)
        self.assertEqual(self.run_sign("--test", self.source, self.path("release", "x.exe"))[0], 1)   # in other letters
        self.assertEqual(os.listdir(self.path("Release")), ["FFB Co-op.exe"])
        for same in (self.source, self.path("unsigned", "ffb co-op.EXE")):
            self.assertEqual(self.run_sign("--test", self.source, same)[0], 1)
            self.assertTrue(os.path.exists(self.source))


@unittest.skipIf(os.name == "nt", "the builds are started from magto-mini")
class Builds(unittest.TestCase):
    """The build scripts leave no exe of an earlier build, signed or not, even when the new build fails."""

    def test_an_older_exe_is_gone(self):
        for script, exe in (("vm_release_build", "FFB Co-op.exe"), ("vm_dev_build", "FFB Co-op - dev.exe")):
            with self.subTest(script=script), tempfile.TemporaryDirectory() as tmp:
                shutil.copytree(os.path.join(os.path.dirname(HERE), "tools"), os.path.join(tmp, "tools"))
                old = [os.path.join(tmp, "build", d, exe) for d in ("unsigned", "Release")]
                password, vm = os.path.join(tmp, "password"), os.path.join(tmp, "win11-ssh")
                for path, text in [(p, "old") for p in old] + [(password, "made-up\n"), (vm, "#!/bin/sh\nexit 7\n")]:
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    with open(path, "w") as f:
                        f.write(text)
                os.chmod(password, 0o600)
                os.chmod(vm, 0o700)
                r = subprocess.run(["bash", os.path.join(tmp, "tools", script + ".sh"), "--booked", "0" * 40],
                                   env=dict(os.environ, FFB_VM_TOOLS=tmp, FFB_DEV_PASSWORD_FILE=password),
                                   stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
                self.assertEqual(r.returncode, 7, r.stdout + r.stderr)   # it got as far as the VM, which failed it
                self.assertEqual([p for p in old if os.path.exists(p)], [])


class CheckCommand(Case):
    def test_the_build_it_is(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "FFB Co-op.exe")
            with open(path, "wb") as f:
                f.write(S.sign(made.exe()))
            for sha256, want in ((hashlib.sha256(made.exe()).hexdigest().upper(), 0), ("0" * 64, 1), (None, 0)):
                out = io.StringIO()
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                    rc = ac.main(["check", path] + (["--unsigned-sha256", sha256] if sha256 else []))
                self.assertEqual(rc, want, out.getvalue())
            self.assertEqual(ac.main(["check", os.path.join(tmp, "nothing.exe")]), 1)


if __name__ == "__main__":
    unittest.main()
