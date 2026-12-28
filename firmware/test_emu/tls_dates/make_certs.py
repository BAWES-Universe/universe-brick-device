"""Throwaway certificates for one run: a root, an intermediate and server certificates with chosen
days. Writes certs.h (for the test) and root.pem (for the certificate bundle) into argv[1]."""
import datetime as dt
import pathlib
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID

OUT = pathlib.Path(sys.argv[1])


def day(y, m=1, d=1):
    return dt.datetime(y, m, d, tzinfo=dt.timezone.utc)


def key():
    return rsa.generate_private_key(65537, 2048)


def name(cn):
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def cert(cn, k, issuer, issuer_key, start, end, ca, host=None):
    b = (x509.CertificateBuilder().subject_name(name(cn)).issuer_name(name(issuer))
         .public_key(k.public_key()).serial_number(x509.random_serial_number())
         .not_valid_before(start).not_valid_after(end)
         .add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True))
    if host:
        b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(host)]), critical=False)
    return b.sign(issuer_key, hashes.SHA256()).public_bytes(serialization.Encoding.PEM).decode()


def pem_key(k):
    return k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                           serialization.NoEncryption()).decode()


root_key, mid_key, leaf_key = key(), key(), key()
other_key = key()
root = cert("Test Root", root_key, "Test Root", root_key, day(2020), day(2040), True)
mid = cert("Test Middle", mid_key, "Test Root", root_key, day(2020), day(2040), True)
old_mid = cert("Test Middle", mid_key, "Test Root", root_key, day(2020), day(2025), True)
leaf = cert("leaf", leaf_key, "Test Middle", mid_key, day(2026), day(2027), False, "brick.test")
old_leaf = cert("leaf", leaf_key, "Test Middle", mid_key, day(2024), day(2025), False, "brick.test")
stranger = cert("Test Root", other_key, "Test Root", other_key, day(2020), day(2040), True)
strange_mid = cert("Test Middle", mid_key, "Test Root", other_key, day(2020), day(2040), True)
assert stranger


def c(var, text):
    return f"static const char {var}[] =\n" + "".join(f'    "{line}\\n"\n' for line in text.splitlines()) + ";\n"


(OUT / "root.pem").write_text(root)
(OUT / "certs.h").write_text("".join([
    c("CHAIN_GOOD", leaf + mid), c("CHAIN_OLD_LEAF", old_leaf + mid), c("CHAIN_OLD_MIDDLE", leaf + old_mid),
    c("CHAIN_STRANGER", leaf + strange_mid), c("LEAF_KEY", pem_key(leaf_key))]))
