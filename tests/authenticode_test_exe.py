"""Small made-up exes with made-up Authenticode signatures, for test_authenticode.py and test_publish.py (#71).

Written from the formats, not with the code under test: the PE header (Microsoft's "PE Format"), Authenticode's
SignedData (Microsoft's "Windows Authenticode Portable Executable Signature Format", RFC 5652) and the time stamp
(RFC 3161). The certificates are made on the spot, below a root of our own that the tests put in Microsoft's place."""
import datetime, hashlib, struct

UTC = datetime.timezone.utc
NOW = datetime.datetime(2026, 12, 29, 12, 0, 0, tzinfo=UTC)
PUBLISHER_ID = "1.3.6.1.4.1.311.97.11.22.33.44"
CODE_SIGNING, TIME_STAMPING = "1.3.6.1.5.5.7.3.3", "1.3.6.1.5.5.7.3.8"


def exe(version=(6, 0, 0, 0)):
    """An unsigned 64-bit exe: a header, and a version resource's fixed part where the sections would be."""
    optional = struct.pack("<H", 0x20B) + bytes(106) + struct.pack("<I", 16) + bytes(16 * 8)
    head = b"MZ" + bytes(58) + struct.pack("<I", 64) + b"PE\0\0" + struct.pack("<2H3I2H", 0x8664, 0, 0, 0, 0, 240, 0x22)
    ms, ls = version[0] << 16 | version[1], version[2] << 16 | version[3]
    info = struct.pack("<13I", 0xFEEF04BD, 0x10000, ms, ls, ms, ls, 0x3F, 0, 0x40004, 1, 0, 0, 0)
    return (head + optional + b"code" * 40 + info).ljust(1024, b"\0")


CHECKSUM, ENTRY = 64 + 24 + 64, 64 + 24 + 112 + 32   # where exe() has those two header fields


def tlv(tag, *parts):
    body = b"".join(parts)
    n = len(body)
    size = bytes([n]) if n < 128 else bytes([0x80 + (n.bit_length() + 7) // 8]) + n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([tag]) + size + body


def oid(text):
    a, b, *rest = map(int, text.split("."))
    out = b""
    for n in [40 * a + b] + rest:
        part = bytes([n & 0x7F])
        while n := n >> 7:
            part = bytes([n & 0x7F | 0x80]) + part
        out += part
    return tlv(0x06, out)


SHA256 = tlv(0x30, oid("2.16.840.1.101.3.4.2.1"), tlv(0x05))
RSA = tlv(0x30, oid("1.2.840.113549.1.1.1"), tlv(0x05))


def covered(data):
    """The digest that signs exe() `data`, signed or not: of all but the two header fields and the signature table."""
    return hashlib.sha256(data[:CHECKSUM] + data[CHECKSUM + 4:ENTRY] + data[ENTRY + 8:1024]).digest()


class Party:
    """A key and its certificate. issuer None: a root."""

    def __init__(self, name, issuer=None, ca=False, usages=(), start=NOW - datetime.timedelta(days=1), days=3):
        from cryptography import x509
        from cryptography.hazmat.primitives import hashes
        from cryptography.hazmat.primitives.asymmetric import rsa
        self.key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
        subject = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, name)])
        b = (x509.CertificateBuilder().subject_name(subject).public_key(self.key.public_key())
             .issuer_name(issuer.certificate.subject if issuer else subject).serial_number(x509.random_serial_number())
             .not_valid_before(start).not_valid_after(start + datetime.timedelta(days=days))
             .add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True))
        if usages:
            b = b.add_extension(x509.ExtendedKeyUsage([x509.ObjectIdentifier(u) for u in usages]), critical=False)
        self.certificate = b.sign((issuer or self).key, hashes.SHA256())

    def der(self):
        from cryptography.hazmat.primitives.serialization import Encoding
        return self.certificate.public_bytes(Encoding.DER)


def signed_data(party, chain, kind, content, unsigned=b"", spoil=False, says=None, signers=1):
    """A SignedData by `party` over `content`, one DER element. -> (its bytes, the signature value)."""
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import padding
    body = content[2 + (content[1] & 0x7F if content[1] & 0x80 else 0):]   # without its tag and length
    attrs = (tlv(0x30, oid("1.2.840.113549.1.9.3"), tlv(0x31, oid(says or kind)))
             + tlv(0x30, oid("1.2.840.113549.1.9.4"), tlv(0x31, tlv(0x04, hashlib.sha256(body).digest()))))
    value = party.key.sign(tlv(0x31, attrs), padding.PKCS1v15(), hashes.SHA256())
    if spoil:
        value = bytes([value[0] ^ 1]) + value[1:]
    c = party.certificate
    serial = c.serial_number.to_bytes(c.serial_number.bit_length() // 8 + 1, "big")
    if callable(unsigned):
        unsigned = unsigned(value)
    signer = tlv(0x30, tlv(0x02, b"\1"), tlv(0x30, c.issuer.public_bytes(), tlv(0x02, serial)), SHA256, tlv(0xA0, attrs),
                 RSA, tlv(0x04, value), unsigned)
    data = tlv(0x30, tlv(0x02, b"\1"), tlv(0x31, SHA256), tlv(0x30, oid(kind), tlv(0xA0, content)),
               tlv(0xA0, *(p.der() for p in [party, *chain])), tlv(0x31, signer * signers))
    return tlv(0x30, oid("1.2.840.113549.1.7.2"), tlv(0xA0, data))


def time_stamp(party, chain, value, when):
    """The unsigned attribute that holds the time stamp `party` gives the signature `value`."""
    imprint = tlv(0x30, SHA256, tlv(0x04, hashlib.sha256(value).digest()))
    info = tlv(0x30, tlv(0x02, b"\1"), oid("1.2.3.4"), imprint, tlv(0x02, b"\7"), tlv(0x18, when.strftime("%Y%m%d%H%M%SZ").encode()))
    token = signed_data(party, chain, "1.2.840.113549.1.9.16.1.4", tlv(0x04, info))
    return tlv(0xA1, tlv(0x30, oid("1.3.6.1.4.1.311.3.3.1"), tlv(0x31, token)))


class Service:
    """What Artifact Signing and its time stamp server are to a real exe: a root, an authority, a publisher, a stamper."""

    def __init__(self):
        start = NOW - datetime.timedelta(days=200)
        self.root = Party("Test root", ca=True, start=start, days=9000)
        self.ca = Party("Test authority", self.root, ca=True, start=start, days=900)
        self.publisher = self.new_publisher()
        self.stamper = Party("Test stamper", self.ca, usages=[TIME_STAMPING], start=start, days=300)

    def new_publisher(self, name="Test publisher", issuer=None, usages=(CODE_SIGNING, "1.3.6.1.4.1.311.97.1.0", PUBLISHER_ID), **kw):
        return Party(name, issuer or self.ca, usages=usages, **kw)

    def sign(self, data, publisher=None, stamper=None, when=NOW, stamp=True, stamped_value=None, spoil=False,
             between=(), kind="1.3.6.1.4.1.311.2.1.4", after=b"", header=(0x200, 2), **how):
        digest = tlv(0x30, SHA256, tlv(0x04, covered(data)))
        content = tlv(0x30, tlv(0x30, oid("1.3.6.1.4.1.311.2.1.15")), digest)
        unsigned = (lambda value: time_stamp(stamper or self.stamper, [self.ca], stamped_value or value, when)) if stamp else b""
        blob = signed_data(publisher or self.publisher, [self.ca, *between], kind, content, unsigned, spoil, **how) + after
        size = 8 + len(blob)
        table = struct.pack("<IHH", size, *header) + blob + bytes(-size % 8)
        out = bytearray(data + table)
        struct.pack_into("<2I", out, ENTRY, len(data), len(table))
        struct.pack_into("<I", out, CHECKSUM, 0x12345)   # signing tools write one; Windows does not sign it
        return bytes(out)
