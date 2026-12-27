#!/usr/bin/env python3
"""Check published artifacts against the Orbis pins, separately from cosign's TUF/Rekor check."""
import argparse
import base64
import calendar
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519

def require(condition, reason):
    if not condition:
        raise SystemExit(reason)

def decode(value, limit):
    result = base64.b64decode(value, validate=True)
    require(0 < len(result) <= limit, "Unexpected size in signature bundle")
    return result

def verify(folder, tag, commit):
    repo = "https://github.com/DementreX/Dementre-Store-PS4"
    ref = "refs/tags/" + tag
    workflow = repo + "/.github/workflows/orbis-probe.yml@" + ref
    envelope = (folder/"dementre-update.sig").read_bytes()
    raw, public = envelope[:64], envelope[64:108]
    manifest = (folder/"dementre-update.json").read_bytes()
    require(108 < len(envelope) <= 65536 and 0 < len(manifest) <= 65536, "Update metadata size")
    subject = raw + public + manifest
    bundle = json.loads(envelope[108:])
    require(bundle["mediaType"] == "application/vnd.dev.sigstore.bundle.v0.3+json", "Sigstore version")
    message = bundle["messageSignature"]
    signature = decode(message["signature"], 128)
    digest = message["messageDigest"]
    require(digest["algorithm"] == "SHA2_256" and
            decode(digest["digest"], 32) == hashlib.sha256(subject).digest(), "Subject digest")
    material = bundle["verificationMaterial"]
    leaf = x509.load_der_x509_certificate(decode(material["certificate"]["rawBytes"], 8192))
    stamp, = material["timestampVerificationData"]["rfc3161Timestamps"]
    pins = (Path(__file__).resolve().parents[1]/"src/sigstore_trust.hpp").read_text()
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        def openssl(*args):
            return subprocess.check_output(["openssl", *args], cwd=tmp, text=True)
        for name in ("fulcio", "tsaSigner", "tsaRoot"):
            encoded = pins.split(f"{name}[]=", 1)[1].split(";", 1)[0]
            der = decode("".join(re.findall(r'"([^"]+)"', encoded)), 1024)
            (tmp/name).write_bytes(x509.load_der_x509_certificate(der).public_bytes(serialization.Encoding.PEM))
        (tmp/"leaf").write_bytes(leaf.public_bytes(serialization.Encoding.PEM))
        (tmp/"ts").write_bytes(decode(stamp["signedTimestamp"], 4096))
        (tmp/"sig").write_bytes(signature)
        details = openssl("ts", "-reply", "-in", "ts", "-text")
        require("Hash Algorithm: sha256" in details and "Status: Granted." in details, "Timestamp format")
        when = details.split("Time stamp: ", 1)[1].splitlines()[0]
        epoch = str(calendar.timegm(time.strptime(when, "%b %d %H:%M:%S %Y GMT")))
        openssl("ts", "-verify", "-in", "ts", "-data", "sig", "-attime", epoch,
                "-CAfile", "tsaRoot", "-untrusted", "tsaSigner")
        openssl("verify", "-attime", epoch, "-partial_chain", "-trusted", "fulcio", "leaf")
    names = leaf.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
    require(list(names) == [x509.UniformResourceIdentifier(workflow)], "Incorrect workflow or tag")
    eku = leaf.extensions.get_extension_for_class(x509.ExtendedKeyUsage).value
    require(list(eku) == [x509.oid.ExtendedKeyUsageOID.CODE_SIGNING], "Code signing EKU")
    claims = {8: "https://token.actions.githubusercontent.com", 9: workflow, 11: "github-hosted",
              12: repo, 14: ref, 15: "1501072233", 17: "325614126", 18: workflow, 20: "push"}
    if commit:
        claims.update({10: commit, 13: commit, 19: commit})
    for number, expected in claims.items():
        oid = x509.ObjectIdentifier(f"1.3.6.1.4.1.57264.1.{number}")
        encoded = leaf.extensions.get_extension_for_oid(oid).value.value
        require(len(expected) < 128 and encoded == bytes([12, len(expected)]) + expected.encode("ascii"),
                f"Incorrect Fulcio claim {number}")
    leaf.public_key().verify(signature, subject, ec.ECDSA(hashes.SHA256()))
    key = serialization.load_der_public_key(public)
    require(isinstance(key, ed25519.Ed25519PublicKey), "Wrong release key type")
    key.verify(raw, manifest)
    meta = json.loads(manifest)
    require("v"+meta["version"] == tag and meta["filename"] == "Dementre-Store-PS4.pkg", "Release identity")
    pkg = folder/meta["filename"]
    with pkg.open("rb") as f:
        sha = hashlib.file_digest(f, "sha256").hexdigest()
    require(pkg.stat().st_size == meta["size"] and meta["sha256"] == sha, "Package digest")
    require((folder/"SHA256SUMS").read_text() == f"{sha}  {pkg.name}\n", "Published checksums")
    print("Verified", workflow, when, sha)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("tag")
    parser.add_argument("--commit")
    args = parser.parse_args()
    verify(args.folder, args.tag, args.commit)
