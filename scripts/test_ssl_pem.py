"""Run in-memory SqueakSSL handshakes with temporary OpenSSL test keys."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(binary, folder):
    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=folder, check=True,
                       stdin=subprocess.DEVNULL, timeout=30)

    def check(name, pem, valid=True):
        path = folder / name
        if pem is not None:
            path.write_bytes(pem)
        args = [binary, path] if valid else [binary, folder / "rsa.pem", path]
        subprocess.run(args, stdin=subprocess.DEVNULL, check=True, timeout=10)
        print("PASS", name, flush=True)

    for kind, option in (("rsa", "rsa_keygen_bits:2048"), ("ec", "ec_paramgen_curve:P-256")):
        openssl("genpkey", "-algorithm", kind.upper(), "-pkeyopt", option, "-out", "key")
        openssl("req", "-new", "-x509", "-key", "key", "-subj", "/CN=localhost",
                "-days", "1", "-out", "cert")
        openssl("pkey", "-in", "key", "-traditional", "-out", "traditional")
        cert = (folder / "cert").read_bytes()
        key = (folder / "key").read_bytes()
        check(kind + ".pem", cert + key)
        check(kind + "-traditional.pem", (folder / "traditional").read_bytes() + cert)

    openssl("pkcs8", "-topk8", "-in", "key", "-passout", "pass:test", "-out", "encrypted")
    check("encrypted.pem", cert + (folder / "encrypted").read_bytes(), False)
    check("missing.pem", None, False)
    check("empty.pem", b"", False)
    check("garbage.pem", b"not a PEM file", False)
    check("no-key.pem", cert, False)
    check("no-cert.pem", key, False)
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256", "-out", "other")
    check("mismatched.pem", cert + (folder / "other").read_bytes(), False)
    check("nul.pem", cert + b"\x00" + key, False)
    check("bad-base64.pem", cert + key.replace(b"KEY-----\n", b"KEY-----\n!", 1), False)
    check("bad-end.pem", cert + key.replace(b"END PRIVATE", b"END RSA PRIVATE"), False)
    check("truncated.pem", cert + key[:60], False)
    check("oversize.pem", cert + key + b" " * (256 * 1024), False)
    if hasattr(os, "mkfifo"):
        os.mkfifo(folder / "pipe")
        check("pipe", None, False)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sqssl-") as tmp:
        run(Path(sys.argv[1]).resolve(), Path(tmp))
