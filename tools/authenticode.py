"""Sign FFB Co-op.exe with Azure Artifact Signing, and check such a signature (#71, docs/SPEC.md "The exe's signature").

    python tools/authenticode.py sign [--dev]      # build/unsigned/<exe> -> build/Release/<exe>
    python tools/authenticode.py sign --test IN OUT
    python tools/authenticode.py check FILE [--unsigned-sha256 HEX]

This is the signature Windows shows as the file's publisher. The ed25519 ones on games.json are tools/signing.py's.

`sign` runs on magto-mini, never in the VM. It first deletes the exe in build/Release, so a run that stops leaves none
there for tools/publish.py to take. Then it gets an access token from Microsoft with the client secret, and jsign signs a
copy and has Microsoft's time stamp server stamp it. Only the file's digest leaves this computer, never the file, so the
dev exe's password does not either. The copy goes to build/Release only when `check` passes on it and it is the unsigned
file plus a signature and nothing else.

The client secret is read from the environment variable AZ_CLIENT_SECRET and nowhere else; never type its value in a
command. It goes to Microsoft's login
in the request's body; jsign gets the token, not the secret, in its own environment. Neither is on a command line, in a
file or in any output. Which account signs is in ~/.config/coopmods/azure-signing.json (mode 600), and never in this repo.

`check` needs no secret, no network and no Windows. It refuses, and says which: a file with no signature, one changed after
it was signed, one whose certificate does not lead to Microsoft's root below, one not time-stamped (the certificates last
three days; the stamp is what keeps the signature valid after that), and one signed by another publisher than
EXPECTED_PUBLISHER. It prints the sha256 of the file as it was before signing, which tools/vm_release_build.sh prints for
the build: with --unsigned-sha256 the two must agree, which proves a signed release is that build. It does not ask whether
the certificate was revoked. Windows' own verdict is in tools/defender_scan.py's report.

--test signs any exe into any place but build/Release, and does not ask who the publisher is: it prints it.
"""
import argparse, collections, datetime, hashlib, json, os, re, stat, struct, subprocess, sys, tempfile
import http.client, urllib.error, urllib.parse, urllib.request

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Who must have signed what we publish: the id that Artifact Signing puts in every certificate of our certificate profile,
# the same through the daily renewals (Microsoft: "Certificate profile EKU"). It is new if the profile is made anew.
# As `sign --test` printed it for the first real signature, 2026-12-29. Were it None, nothing would pass `check` or a publish.
EXPECTED_PUBLISHER = "1.3.6.1.4.1.311.97.681622750.340100503.306974991.804706864"

SECRET_ENV = "AZ_CLIENT_SECRET"
CONFIG = os.path.join("~", ".config", "coopmods", "azure-signing.json")
CONFIG_KEYS = ("client_id", "tenant_id", "endpoint", "account", "certificate_profile")
LOGIN = "https://login.microsoftonline.com"
SCOPE = "https://codesigning.azure.net/.default"
TIMESTAMP_URL = "http://timestamp.acs.microsoft.com"   # http is the documented form: the stamp is itself signed

# Java and jsign, on the external disk (site/README.md, "Signing the exe").
TOOLS_DIR = os.environ.get("FFB_CODESIGN_TOOLS", "/Volumes/dev/tools/ffb-codesign")
JAVA = os.path.join(TOOLS_DIR, "temurin-jre-21.0.13.1+2", "Contents", "Home", "bin", "java")
JSIGN = os.path.join(TOOLS_DIR, "jsign-7.7", "jsign-7.7.jar")
JSIGN_SHA256 = "61045bff112a523422fc0a8aa90b45c3606666608ad07b180809adc25dea4db1"
TOKEN_ENV = "FFB_SIGNING_TOKEN"
JSIGN_TIMEOUT_S = 300

RELEASE_DIR = os.path.join(REPO, "build", "Release")      # what tools/publish.py publishes from
UNSIGNED_DIR = os.path.join(REPO, "build", "unsigned")    # what tools/vm_release_build.sh and vm_dev_build.sh make
EXE_NAMES = {False: "FFB Co-op.exe", True: "FFB Co-op - dev.exe"}

# "Microsoft Identity Verification Root Certificate Authority 2020", valid to 2045: Artifact Signing's certificates and
# Microsoft's time stamps both lead to it. From https://www.microsoft.com/pkiops/docs/repository.htm; sha256
# 5367f20c7ade0e2bca790915056d086b720c33c1fa2a2661acf787e3292e1270.
ROOT_PEM = b"""\
-----BEGIN CERTIFICATE-----
MIIFzDCCA7SgAwIBAgIQVJjS0dRbGZVIE3nIEcCHmTANBgkqhkiG9w0BAQwFADB3
MQswCQYDVQQGEwJVUzEeMBwGA1UEChMVTWljcm9zb2Z0IENvcnBvcmF0aW9uMUgw
RgYDVQQDEz9NaWNyb3NvZnQgSWRlbnRpdHkgVmVyaWZpY2F0aW9uIFJvb3QgQ2Vy
dGlmaWNhdGUgQXV0aG9yaXR5IDIwMjAwHhcNMjAwNDE2MTgzNjE2WhcNNDUwNDE2
MTg0NDQwWjB3MQswCQYDVQQGEwJVUzEeMBwGA1UEChMVTWljcm9zb2Z0IENvcnBv
cmF0aW9uMUgwRgYDVQQDEz9NaWNyb3NvZnQgSWRlbnRpdHkgVmVyaWZpY2F0aW9u
IFJvb3QgQ2VydGlmaWNhdGUgQXV0aG9yaXR5IDIwMjAwggIiMA0GCSqGSIb3DQEB
AQUAA4ICDwAwggIKAoICAQCzkSoHgwZn/Z6d4MfAt6TmQgR/D6bbX/vVWtdFoPt3
C/CA86ZtWk15U9ighoRXRSDHolT7x6K/isduNfOiFcQvTuNKhZZJDf++mdgU9rwn
B+5Cmyv1C5IG5P1pE2WokXLymITrgz0O5NdxEkghyw3t9kdJt5v5yccXtoRP/7is
mtdzZ0mF44a9N0DQJYbU3rXCbWJq1al4vC1vSfnlbBQU/RTH02UWN97LbrxeKY39
YpsVLNYF5rmJMjOjYsfX1lJnCMQu9FYrnguHzOyntKaq6wXNGVelOgsEJxyRZ54t
Yi0vHr7awCDLBBnKM/uJvpjicqByNb554ZyDb+RtF2+Q8z0AhnU4jtDgSZq729P4
MMrVV4hoTXLTv21/cdj9vQ2ukmRIt1tveSa1zZuVIYTR7w8yPXtXjPNFB0x84F4Y
DjV2i22eyzZ0qwX44HNdMlaUZ5clCsY1PZSX58FEi4D9wfj0dBnlMPYG+yFXPgYc
i2sVhidJe4KTylnodUfoPzj0x1N5oLa04lxR771fOMET5ngMlVouxUBZKMwPJMDs
ugl3I5k4prYc2se6ILbXN9h/N68I4ztx225zG32ZcrDkhjNZdLUWAHtQbcaGE9r9
xDmCPSQAmmDaupTABVEsNKxQmROHu7MFgLJNMAJcuCaDXbRjc++uI5VPYCi+N9Vb
pQIDAQABo1QwUjAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNV
HQ4EFgQUyH7SaoUqG8oZmAQHJ89QEE9oqKIwEAYJKwYBBAGCNxUBBAMCAQAwDQYJ
KoZIhvcNAQEMBQADggIBAK9q3eYZ5y2UQxlOy+lQlWSlA5ECi+I2gDsVolLCFhm2
alpddEMw9Jv/YHQJsSEekBZtxSSPXGaIY/RPzH3yEkxAEIsBn9qpyK7ylRvPnQXr
ST50oGhb5VYsZRyCflPaVtlGF3mSRcQQNghSKRfLL6byftRpJIoej7BzDcwcSquy
qu2nkWMBZCKoMrh+MiizZ3MtkbTcMQEL90cKpvHXSu1WYMQsCKN7QLC8dCdSh9a+
iN03ioluZ4gd9cldoP62qzqA1xqXPBc2IkEerE3Vg+Y8OL1PMOlUqdO2BMMydmG7
sBjFKxizwIDVt5WwXlFNIvzsWKro2JS0pS7tkt7nGHwhV91VY/e/bc0f0qZ3KHDH
4ls6WwjSW07IAJaz4YM2r4YKZVx09ursemp0oPBL7u+Uo6xQ8oft1zowg8n7fVe+
5eP4QcrlZK6zo+xY7IWazO+56vNWGLlcc5qvxXcXg1nbNxoYclSlQdK2I3WjQ5rl
d3yWebdBjb/s3ICgn9F3dVhfNRPgJRpnC33OJfoHCuRhIdjUHOUHxjaZ9JbQxhX+
Ts3Xroud2xb9BMaSvdSI5qmjqrv3ZDg7X8wM0DW+dBkDpsWqTKJhNoI+HfMrvJdd
20t4Oy31O+9gI+j17AsjNpWvmGa/U9N7uGlKKpZmacSUxvRfbqyYeIiABlyisu2i
-----END CERTIFICATE-----
"""


class Refused(Exception):
    """Why a file is not signed, or not signed as it must be. The message never holds a secret or a token."""


# ---- the exe -----------------------------------------------------------------------------------------

Pe = collections.namedtuple("Pe", "checksum entry table size")   # offsets of the two header fields; the signature table


def read_pe(data):
    """Where a 64-bit exe's checksum and signature table are. table and size are 0 when there is no signature."""
    try:
        if data[:2] != b"MZ":
            raise Refused("this is not a Windows exe")
        nt = struct.unpack_from("<I", data, 0x3C)[0]
        optional = nt + 24
        if data[nt:nt + 4] != b"PE\0\0" or struct.unpack_from("<H", data, optional)[0] != 0x20B:
            raise Refused("this is not a 64-bit Windows exe")
        if struct.unpack_from("<I", data, optional + 108)[0] < 5:
            raise Refused("this exe has no room for a signature in its header")
        entry = optional + 112 + 4 * 8   # IMAGE_DIRECTORY_ENTRY_SECURITY
        return Pe(optional + 64, entry, *struct.unpack_from("<2I", data, entry))
    except struct.error:
        raise Refused("this is not a whole Windows exe")


def unsigned_bytes(data):
    """The file as it was before it was signed: without the signature table, and with the header fields that signing
    fills in (the table's place and the checksum) zero, as our linker leaves them."""
    pe = read_pe(data)
    out = bytearray(data[:pe.table] if pe.table else data)
    out[pe.entry:pe.entry + 8] = bytes(8)
    out[pe.checksum:pe.checksum + 4] = bytes(4)
    return bytes(out)


def signed_part(data, pe):
    """The bytes an exe's signature covers: all but the checksum, the table's place and the table."""
    return data[:pe.checksum] + data[pe.checksum + 4:pe.entry] + data[pe.entry + 8:pe.table]


# ---- the signature (Authenticode: a CMS SignedData, RFC 5652, in the exe; its time stamp, RFC 3161, is one too) --------

Der = collections.namedtuple("Der", "tag body whole")   # one DER element: its tag, its content, all its bytes

OID_SIGNED_DATA = "1.2.840.113549.1.7.2"
OID_INDIRECT_DATA = "1.3.6.1.4.1.311.2.1.4"
OID_TST_INFO = "1.2.840.113549.1.9.16.1.4"
OID_CONTENT_TYPE = "1.2.840.113549.1.9.3"
OID_MESSAGE_DIGEST = "1.2.840.113549.1.9.4"
OID_TIMESTAMP = "1.3.6.1.4.1.311.3.3.1"
OID_CODE_SIGNING = "1.3.6.1.5.5.7.3.3"
OID_TIME_STAMPING = "1.3.6.1.5.5.7.3.8"
PUBLISHER_ID_PREFIX = "1.3.6.1.4.1.311.97."
NOT_A_PUBLISHER_ID = "1.3.6.1.4.1.311.97.1.0"   # in every Artifact Signing certificate, whoever's it is
HASHES = {"2.16.840.1.101.3.4.2.1": "sha256", "2.16.840.1.101.3.4.2.2": "sha384", "2.16.840.1.101.3.4.2.3": "sha512"}
RSA_WITH = {"1.2.840.113549.1.1.1": None, "1.2.840.113549.1.1.11": "sha256", "1.2.840.113549.1.1.12": "sha384",
            "1.2.840.113549.1.1.13": "sha512"}


def der(data, at=0):
    """The DER element at `at`. Raises ValueError or IndexError when it is not a whole one."""
    tag, length, start = data[at], data[at + 1], at + 2
    if tag & 0x1F == 0x1F or length == 0x80 or length > 0x84:
        raise ValueError("unsupported DER")
    if length > 0x80:
        start += length - 0x80
        length = int.from_bytes(data[at + 2:start], "big")
    if start + length > len(data):
        raise ValueError("the DER ends early")
    return Der(tag, data[start:start + length], data[at:start + length])


def children(element, tag=None):
    """The elements inside `element`, which must have `tag` when one is given."""
    if tag is not None and element.tag != tag:
        raise ValueError(f"DER tag {element.tag:#x}, expected {tag:#x}")
    out, at = [], 0
    while at < len(element.body):
        out.append(der(element.body, at))
        at += len(out[-1].whole)
    return out


def oid(element):
    if element.tag != 0x06:
        raise ValueError("not an object identifier")
    parts, n = [], 0
    for b in element.body:
        n = n << 7 | b & 0x7F
        if not b & 0x80:
            parts.append(n)
            n = 0
    first = min(parts[0] // 40, 2)
    return ".".join(map(str, [first, parts[0] - 40 * first] + parts[1:]))


def hash_name(algorithm):
    name = HASHES.get(oid(children(algorithm, 0x30)[0]))
    if name is None:
        raise ValueError("a hash that is not SHA-256, SHA-384 or SHA-512")
    return name


def attributes(element):
    """{oid: the first value} of a signer's signed or unsigned attributes."""
    out = {}
    for attribute in children(element):
        name, values = children(attribute, 0x30)
        out.setdefault(oid(name), children(values, 0x31)[0])
    return out


Signed = collections.namedtuple("Signed", "content certificates signer unsigned signature")


def read_signed_data(element, content_type):
    """The CMS SignedData in `element`, whose one signer's own signature over content of `content_type` holds. Whether
    that signer is to be trusted is trusted_at's to say. Raises ValueError when it does not hold."""
    from cryptography import x509
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import padding, rsa
    kind, wrapped = children(element, 0x30)
    if oid(kind) != OID_SIGNED_DATA:
        raise ValueError("not signed data")
    _version, _digests, encapsulated, *rest = children(children(wrapped, 0xA0)[0], 0x30)
    kind, wrapped = children(encapsulated, 0x30)
    if oid(kind) != content_type:
        raise ValueError("signed data of another kind")
    content = children(wrapped, 0xA0)[0]
    certificates = [x509.load_der_x509_certificate(c.whole) for e in rest if e.tag == 0xA0 for c in children(e)]
    signers = children(rest[-1], 0x31)
    if len(signers) != 1:
        raise ValueError(f"{len(signers)} signers, expected one")
    _version, who, digest, signed, algorithm, signature, *unsigned = children(signers[0], 0x30)

    if who.tag == 0x30:   # the certificate's issuer and serial number
        issuer, serial = children(who)
        number = int.from_bytes(serial.body, "big", signed=True)
        mine = [c for c in certificates if c.serial_number == number and c.issuer.public_bytes() == issuer.whole]
    else:                 # or its key's identifier
        mine = [c for c in certificates if key_identifier(c) == who.body]
    if not mine:
        raise ValueError("the signer's certificate is not there")
    name = hash_name(digest)
    if signed.tag != 0xA0:
        raise ValueError("no signed attributes")
    says = attributes(signed)
    if oid(says[OID_CONTENT_TYPE]) != content_type:
        raise ValueError("the signature is of another kind of content")
    if says[OID_MESSAGE_DIGEST].body != hashlib.new(name, content.body).digest():
        raise ValueError("the signed content was changed")
    rsa_with = oid(children(algorithm, 0x30)[0])
    if rsa_with not in RSA_WITH or RSA_WITH[rsa_with] not in (None, name):
        raise ValueError("a signature that is not RSA")
    key = mine[0].public_key()
    if not isinstance(key, rsa.RSAPublicKey):
        raise ValueError("a signer's key that is not RSA")
    try:   # signed as a SET, stored under another tag (RFC 5652, 5.4)
        key.verify(signature.body, b"\x31" + signed.whole[1:], padding.PKCS1v15(), getattr(hashes, name.upper())())
    except InvalidSignature:
        raise ValueError("the signature is not the signer's")
    return Signed(content, certificates, mine[0], attributes(unsigned[0]) if unsigned else {}, signature.body)


def extension(certificate, name):
    """The DER element in a certificate's extension with that object identifier, or None. Read here, because
    cryptography before 42 cannot read the publisher ids in Artifact Signing's certificates."""
    for field in children(der(certificate.tbs_certificate_bytes), 0x30):
        if field.tag == 0xA3:
            for e in children(children(field)[0], 0x30):
                parts = children(e, 0x30)
                if oid(parts[0]) == name:
                    return der(parts[-1].body)
    return None


def key_identifier(certificate):
    value = extension(certificate, "2.5.29.14")
    return value.body if value else None


def is_authority(certificate):
    value = extension(certificate, "2.5.29.19")   # basic constraints: its first field says whether it is one
    return bool(value) and children(value, 0x30)[:1] == [Der(0x01, b"\xff", b"\x01\x01\xff")]


def usages(certificate):
    """The object identifiers of what a certificate may be used for."""
    value = extension(certificate, "2.5.29.37")
    return [oid(u) for u in children(value, 0x30)] if value else []


def valid_at(certificate, when):
    try:
        start, end = certificate.not_valid_before_utc, certificate.not_valid_after_utc
    except AttributeError:   # cryptography before 42
        utc = datetime.timezone.utc
        start, end = certificate.not_valid_before.replace(tzinfo=utc), certificate.not_valid_after.replace(tzinfo=utc)
    return start <= when <= end


def trusted_root():
    from cryptography import x509
    return x509.load_pem_x509_certificate(ROOT_PEM)


def issued(certificate, issuer):
    from cryptography.exceptions import InvalidSignature
    try:
        certificate.verify_directly_issued_by(issuer)
        return True
    except (ValueError, TypeError, InvalidSignature):
        return False


def trusted_at(certificate, others, when, depth=5):
    """True when `certificate`, and each authority from it up to trusted_root, was valid at `when`."""
    if not valid_at(certificate, when):
        return False
    root = trusted_root()
    if valid_at(root, when) and issued(certificate, root):
        return True
    for c in others if depth else ():
        if c != certificate and is_authority(c) and issued(certificate, c) and trusted_at(c, others, when, depth - 1):
            return True
    return False


def stamp_time(signature):
    """When Microsoft's time stamp says `signature` was made."""
    token = signature.unsigned.get(OID_TIMESTAMP)
    if token is None:
        raise Refused("this exe's signature has no time stamp: it would stop being valid when the certificate expires, "
                      "within three days")
    try:
        stamp = read_signed_data(token, OID_TST_INFO)
        _version, _policy, imprint, _serial, at, *_rest = children(der(stamp.content.body), 0x30)
        algorithm, digest = children(imprint, 0x30)
        if digest.body != hashlib.new(hash_name(algorithm), signature.signature).digest():
            raise ValueError("it is another signature's")
        when = datetime.datetime.strptime(at.body.decode("ascii")[:14], "%Y%m%d%H%M%S")
        when = when.replace(tzinfo=datetime.timezone.utc)
    except (ValueError, IndexError, KeyError) as e:
        raise Refused(f"the time stamp on this exe's signature is not valid: {e}")
    if OID_TIME_STAMPING not in usages(stamp.signer) or not trusted_at(stamp.signer, stamp.certificates, when):
        raise Refused("the time stamp on this exe's signature is not Microsoft's")
    return when


Signature = collections.namedtuple("Signature", "publisher ids time unsigned_sha256")


def check(data, expected=None, any_publisher=False):
    """The Signature on the exe `data`. Raises Refused unless it is whole, unchanged, time-stamped, leads to Microsoft's
    root and is by `expected` (default EXPECTED_PUBLISHER; any_publisher: by anyone)."""
    pe = read_pe(data)
    if not pe.table or not pe.size:
        raise Refused("this exe is not signed")
    changed = "this exe was changed after it was signed"
    if pe.table + pe.size != len(data) or pe.size < 8:
        raise Refused(f"{changed}: its signature is not the last thing in the file")
    try:
        import cryptography  # noqa: F401
    except ImportError:
        raise Refused("the Python package `cryptography` is missing (site/README.md, Publishing)")
    length, revision, kind = struct.unpack_from("<IHH", data, pe.table)
    try:
        if (revision, kind) != (0x200, 2) or not 8 <= length <= pe.size:
            raise ValueError("an unknown kind of signature")
        element = der(data[pe.table + 8:pe.table + length])
        if any(data[pe.table + 8 + len(element.whole):]):
            raise ValueError("something follows it")
        signature = read_signed_data(element, OID_INDIRECT_DATA)
        algorithm, digest = children(children(signature.content, 0x30)[1], 0x30)
        now = hashlib.new(hash_name(algorithm), signed_part(data, pe)).digest()
    except (ValueError, IndexError, KeyError) as e:
        raise Refused(f"this exe's signature is not valid: {e}")
    if digest.body != now:
        raise Refused(changed)
    when = stamp_time(signature)
    signer = signature.signer
    if OID_CODE_SIGNING not in usages(signer) or not trusted_at(signer, signature.certificates, when):
        raise Refused("this exe's signature does not lead to Microsoft's root certificate, so it is not by Artifact Signing")
    from cryptography.x509.oid import NameOID
    names = [str(a.value) for a in signer.subject.get_attributes_for_oid(NameOID.COMMON_NAME)]
    ids = [u for u in usages(signer) if u.startswith(PUBLISHER_ID_PREFIX) and u != NOT_A_PUBLISHER_ID]
    found = Signature(names[0] if names else "?", ids, when, hashlib.sha256(unsigned_bytes(data)).hexdigest())
    expected = expected or EXPECTED_PUBLISHER
    if not any_publisher:
        if not expected:
            raise Refused(f"EXPECTED_PUBLISHER in tools/authenticode.py is not set, so nobody's signature is accepted "
                          f"(this one: {who_signed(found)})")
        if expected not in ids:
            raise Refused(f"this exe is signed by another publisher: {who_signed(found)}, expected id {expected}")
    return found


def who_signed(s):
    return f"{s.publisher}, id {', '.join(s.ids) or 'none'}"


def describe(s):
    return f"signed by {who_signed(s)}, time-stamped {s.time:%Y-%m-%d %H:%M:%S} UTC; unsigned sha256 {s.unsigned_sha256}"


# ---- signing -----------------------------------------------------------------------------------------

def load_config():
    path = os.path.expanduser(CONFIG)
    try:
        if os.name != "nt" and os.stat(path).st_mode & (stat.S_IRWXG | stat.S_IRWXO):
            raise Refused(f"{CONFIG} is readable by others than its owner: chmod 600 it")
        with open(path, encoding="utf-8") as f:
            config = json.load(f)
    except (OSError, ValueError) as e:
        raise Refused(f"{CONFIG} could not be read: {type(e).__name__}")
    bad = [k for k in CONFIG_KEYS if not isinstance(config, dict) or not isinstance(config.get(k), str) or not config[k]]
    if bad:
        raise Refused(f"{CONFIG} lacks {', '.join(bad)}")
    config["endpoint"] = config["endpoint"].rstrip("/")
    if not re.fullmatch(r"https://[a-z0-9-]+\.codesigning\.azure\.net", config["endpoint"]):
        raise Refused(f"the endpoint in {CONFIG} is not https://<region>.codesigning.azure.net")   # it gets the token
    return config


LOGIN_ERRORS = {"AADSTS7000215": "the client secret is wrong", "AADSTS7000222": "the client secret has expired",
                "AADSTS700016": "Microsoft does not know the client id", "AADSTS90002": "Microsoft does not know the tenant id"}


def access_token(config, secret):
    """A token for the signing service, about an hour long. Microsoft's own error text names the account, so only its
    code is repeated."""
    body = urllib.parse.urlencode({"grant_type": "client_credentials", "client_id": config["client_id"],
                                   "client_secret": secret, "scope": SCOPE}).encode("ascii")
    url = f"{LOGIN}/{urllib.parse.quote(config['tenant_id'], safe='')}/oauth2/v2.0/token"
    try:
        with urllib.request.urlopen(urllib.request.Request(url, data=body), timeout=30) as r:
            token = json.loads(r.read())["access_token"]
    except urllib.error.HTTPError as e:
        try:
            with e:
                said = e.read()
        except (OSError, http.client.HTTPException):   # the answer was cut off
            said = b""
        code = re.search(rb"AADSTS\d+", said)
        code = code.group().decode("ascii") if code else "no code"
        raise Refused(f"Microsoft refused the login (HTTP {e.code}, {code}): {LOGIN_ERRORS.get(code, 'see the code')}")
    except (OSError, http.client.HTTPException, ValueError, KeyError, TypeError) as e:
        raise Refused(f"no access token from Microsoft's login: {type(e).__name__}")
    if not isinstance(token, str) or not token:
        raise Refused("no access token from Microsoft's login: the answer holds none")
    return token


def run_jsign(path, config, token):
    """Signs and time-stamps the file at `path`, in place."""
    for tool in (JAVA, JSIGN):
        if not os.path.isfile(tool):
            raise Refused(f"{tool} is missing (site/README.md, \"Signing the exe\")")
    with open(JSIGN, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != JSIGN_SHA256:
            raise Refused(f"{JSIGN} is not the jsign this script trusts with the token: its sha256 is another")
    cmd = [JAVA, "-jar", JSIGN, "sign", "--storetype", "TRUSTEDSIGNING", "--keystore", config["endpoint"],
           "--storepass", "env:" + TOKEN_ENV, "--alias", f"{config['account']}/{config['certificate_profile']}",
           "--alg", "SHA-256", "--tsaurl", TIMESTAMP_URL, "--tsmode", "RFC3161",
           "--name", "FFB Co-op", "--url", "https://ffbcoop.com", path]
    # Its own environment: the token, and nothing else that is ours.
    env = {k: os.environ[k] for k in ("PATH", "HOME", "TMPDIR") if k in os.environ}
    env[TOKEN_ENV] = token
    try:
        r = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, errors="replace", timeout=JSIGN_TIMEOUT_S)
    except subprocess.TimeoutExpired:
        raise Refused(f"jsign did not finish within {JSIGN_TIMEOUT_S} seconds")
    if r.returncode != 0:
        said = r.stdout
        for value in sorted([token] + [config[k] for k in CONFIG_KEYS], key=len, reverse=True):
            said = said.replace(value, "[hidden]")
        raise Refused(f"the exe was not signed, jsign exit {r.returncode}:\n{said.strip()[-1500:]}")


def sign(source, dest, any_publisher=False):
    """Signs the exe at `source` into `dest`. When it raises, there is no file at `dest`."""
    if os.path.lexists(dest):
        os.remove(dest)
    secret = os.environ.get(SECRET_ENV, "").strip()
    if not secret:
        raise Refused(f"no client secret: set {SECRET_ENV} for this command")
    if not any_publisher and not EXPECTED_PUBLISHER:
        raise Refused("EXPECTED_PUBLISHER in tools/authenticode.py is not set: run `sign --test IN OUT` once and put the "
                      "id it prints there")
    config = load_config()
    try:
        with open(source, "rb") as f:
            unsigned = f.read()
    except OSError as e:
        raise Refused(f"{source} could not be read ({e.strerror}): build it first")
    if read_pe(unsigned).table:
        raise Refused(f"{source} is signed already")
    if unsigned_bytes(unsigned) != unsigned or len(unsigned) % 8:
        raise Refused(f"{source} has a checksum in its header or an odd length, so its signature could not be taken off "
                      "again to prove what was signed")
    token = access_token(config, secret)
    os.makedirs(os.path.dirname(os.path.abspath(dest)), exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".signing-", dir=os.path.dirname(os.path.abspath(dest))) as tmp:
        path = os.path.join(tmp, os.path.basename(dest))
        with open(path, "wb") as f:
            f.write(unsigned)
        run_jsign(path, config, token)
        with open(path, "rb") as f:
            signed = f.read()
        found = check(signed, any_publisher=any_publisher)
        if unsigned_bytes(signed) != unsigned:
            raise Refused("jsign changed more than the signature: the file under it is not the one it was given")
        os.replace(path, dest)
    return signed, found


def same_path(a, b):
    """True when a and b name one place. Letter case is ignored, as magto-mini's disks ignore it."""
    return os.path.realpath(a).casefold() == os.path.realpath(b).casefold()


# ---- main --------------------------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="what", required=True)
    s = sub.add_parser("sign", help=f"sign the built exe; the client secret is in {SECRET_ENV}")
    s.add_argument("--dev", action="store_true", help="the dev exe")
    s.add_argument("--test", nargs=2, metavar=("IN", "OUT"), help="sign IN into OUT and print who the publisher is")
    c = sub.add_parser("check", help="check a signed exe")
    c.add_argument("file")
    c.add_argument("--unsigned-sha256", metavar="HEX", help="refuse unless it is this build with a signature on it")
    a = ap.parse_args(argv)
    try:
        if a.what == "check":
            with open(a.file, "rb") as f:
                data = f.read()
            found, name = check(data), a.file
            if a.unsigned_sha256 and a.unsigned_sha256.lower() != found.unsigned_sha256:
                raise Refused(f"under its signature this is another build: {found.unsigned_sha256}, "
                              f"not {a.unsigned_sha256.lower()}")
        else:
            if a.test and a.dev:
                ap.error("--test and --dev together")
            source, name = a.test or (os.path.join(d, EXE_NAMES[a.dev]) for d in (UNSIGNED_DIR, RELEASE_DIR))
            if a.test and same_path(os.path.dirname(os.path.abspath(name)), RELEASE_DIR):
                raise Refused("--test does not sign into build/Release, where a publish takes its exe")
            if same_path(source, name):
                raise Refused("IN and OUT are the same file")
            data, found = sign(source, name, any_publisher=bool(a.test))
        print(f"ok: {name}, sha256 {hashlib.sha256(data).hexdigest()}: {describe(found)}")
        return 0
    except (Refused, OSError) as e:
        print(f"REFUSED: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
